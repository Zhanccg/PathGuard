"""Multi-task deep learning architectures for JY61P gait recognition & incremental step detection.

Models included for V2 -> V5 ablation & tuning experiments:
  - v2_cnn1d / v3_cnn1d : GaitNet1DCNN (Conv1D 64 -> Conv1D 128 + SE + dual task heads)
  - v4_cnn_lstm         : GaitNetCNNLSTM (Conv1D front-end + 2-layer BiLSTM + dual task heads)
  - v5_multiscale_bigru : GaitNetMultiScaleResBiGRU (multi-scale residual Conv1D [k=3,5,7] + SE
                          + BiGRU + temporal attention pooling + heatmap-guided tail step head)

All models share the exact same I/O contract:
  Input : x of shape (B, C=6, T)  [e.g., (B, 6, 50) for 1.0s @ 50Hz]
  Output: (activity_logits[B, 7], step_event_logit[B], step_heatmap_logits[B, T])
"""

from typing import Tuple
import torch
import torch.nn as nn
import torch.nn.functional as F

from .constants import NUM_CLASSES


class SEBlock1D(nn.Module):
    """Squeeze-and-Excitation channel attention for 1D sensor feature maps."""

    def __init__(self, channels: int, reduction: int = 8) -> None:
        super().__init__()
        hidden = max(8, channels // reduction)
        self.fc = nn.Sequential(
            nn.AdaptiveAvgPool1d(1),
            nn.Flatten(),
            nn.Linear(channels, hidden),
            nn.ReLU(inplace=True),
            nn.Linear(hidden, channels),
            nn.Sigmoid(),
        )

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        w = self.fc(x).unsqueeze(-1)
        return x * w


class TemporalAttentionPool(nn.Module):
    """Learnable temporal attention pooling focusing on salient gait phases."""

    def __init__(self, channels: int) -> None:
        super().__init__()
        self.scorer = nn.Sequential(
            nn.Conv1d(channels, max(16, channels // 4), kernel_size=1),
            nn.Tanh(),
            nn.Conv1d(max(16, channels // 4), 1, kernel_size=1),
        )

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        # x: (B, C, T) -> (B, C)
        attn = torch.softmax(self.scorer(x), dim=-1)
        return torch.sum(x * attn, dim=-1)


class MultiTaskGaitHead(nn.Module):
    """Shared dual-task head: 7-class activity + frame heatmap + tail incremental step event."""

    def __init__(
        self,
        feat_dim: int,
        num_classes: int = NUM_CLASSES,
        tail_frames: int = 6,
        dropout: float = 0.25,
    ) -> None:
        super().__init__()
        self.tail_frames = max(2, tail_frames)
        self.attn_pool = TemporalAttentionPool(feat_dim)

        # Branch 1: 7-class motion state classifier
        self.activity_head = nn.Sequential(
            nn.Linear(feat_dim * 2, feat_dim),
            nn.BatchNorm1d(feat_dim),
            nn.ReLU(inplace=True),
            nn.Dropout(dropout),
            nn.Linear(feat_dim, num_classes),
        )

        # Branch 2a: Frame-level foot-strike heatmap (auxiliary dense supervision)
        self.heatmap_head = nn.Sequential(
            nn.Conv1d(feat_dim, feat_dim // 2, kernel_size=3, padding=1),
            nn.BatchNorm1d(feat_dim // 2),
            nn.ReLU(inplace=True),
            nn.Conv1d(feat_dim // 2, 1, kernel_size=1),
        )

        # Branch 2b: Tail incremental step-event classifier (fuses tail features + tail heatmap peak + global context)
        self.step_event_head = nn.Sequential(
            nn.Linear(feat_dim * 2 + 2, feat_dim // 2),
            nn.ReLU(inplace=True),
            nn.Dropout(dropout * 0.5),
            nn.Linear(feat_dim // 2, 1),
        )

    def forward(self, feat: torch.Tensor) -> Tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
        # feat: (B, C, T)
        attn_ctx = self.attn_pool(feat)
        max_ctx = torch.max(feat, dim=-1).values
        act_logits = self.activity_head(torch.cat([attn_ctx, max_ctx], dim=1))

        hm_logits = self.heatmap_head(feat).squeeze(1)  # (B, T)
        hm_tail = hm_logits[:, -self.tail_frames:]
        hm_tail_max = torch.max(hm_tail, dim=-1, keepdim=True).values
        hm_tail_mean = torch.mean(hm_tail, dim=-1, keepdim=True)

        tail_feat = feat[:, :, -self.tail_frames:]
        tail_max = torch.max(tail_feat, dim=-1).values
        step_in = torch.cat([tail_max, attn_ctx, hm_tail_max, hm_tail_mean], dim=1)
        step_logit = self.step_event_head(step_in).squeeze(1)  # (B,)

        return act_logits, step_logit, hm_logits


class GaitNet1DCNN(nn.Module):
    """V2 / V3 & Ablation A/B: 1D-CNN multi-task architecture (optional SE block)."""

    def __init__(
        self,
        in_channels: int = 6,
        num_classes: int = NUM_CLASSES,
        tail_frames: int = 5,
        dropout: float = 0.25,
        use_se: bool = True,
    ) -> None:
        super().__init__()
        layers = [
            nn.Conv1d(in_channels, 64, kernel_size=5, padding=2, bias=False),
            nn.BatchNorm1d(64),
            nn.ReLU(inplace=True),
            nn.Conv1d(64, 128, kernel_size=5, padding=2, bias=False),
            nn.BatchNorm1d(128),
            nn.ReLU(inplace=True),
        ]
        if use_se:
            layers.append(SEBlock1D(128))
        layers.extend([
            nn.Conv1d(128, 128, kernel_size=3, padding=1, bias=False),
            nn.BatchNorm1d(128),
            nn.ReLU(inplace=True),
        ])
        self.encoder = nn.Sequential(*layers)
        self.head = MultiTaskGaitHead(128, num_classes=num_classes, tail_frames=tail_frames, dropout=dropout)

    def forward(self, x: torch.Tensor) -> Tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
        feat = self.encoder(x)
        return self.head(feat)


class GaitNetCNNLSTM(nn.Module):
    """V4: Conv1D local waveform extractor + 2-layer Bidirectional LSTM temporal encoder."""

    def __init__(
        self,
        in_channels: int = 6,
        num_classes: int = NUM_CLASSES,
        tail_frames: int = 6,
        hidden_size: int = 64,
        dropout: float = 0.25,
    ) -> None:
        super().__init__()
        self.conv = nn.Sequential(
            nn.Conv1d(in_channels, 64, kernel_size=5, padding=2, bias=False),
            nn.BatchNorm1d(64),
            nn.ReLU(inplace=True),
            nn.Conv1d(64, 96, kernel_size=3, padding=1, bias=False),
            nn.BatchNorm1d(96),
            nn.ReLU(inplace=True),
            SEBlock1D(96),
        )
        self.lstm = nn.LSTM(
            input_size=96,
            hidden_size=hidden_size,
            num_layers=2,
            batch_first=True,
            bidirectional=True,
            dropout=dropout,
        )
        self.head = MultiTaskGaitHead(
            hidden_size * 2, num_classes=num_classes, tail_frames=tail_frames, dropout=dropout
        )

    def forward(self, x: torch.Tensor) -> Tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
        feat = self.conv(x)                     # (B, 96, T)
        seq = feat.transpose(1, 2)              # (B, T, 96)
        out, _ = self.lstm(seq)                 # (B, T, 2*H)
        out = out.transpose(1, 2).contiguous()  # (B, 2*H, T)
        return self.head(out)


class MultiScaleResBlock1D(nn.Module):
    """Inception-style multi-scale residual 1D conv block capturing sharp heel-strikes & cadence."""

    def __init__(self, in_ch: int, out_ch: int, dilation: int = 1) -> None:
        super().__init__()
        b_ch = out_ch // 3
        b_rem = out_ch - 2 * b_ch
        self.b3 = nn.Conv1d(in_ch, b_ch, kernel_size=3, padding=1 * dilation, dilation=dilation, bias=False)
        self.b5 = nn.Conv1d(in_ch, b_ch, kernel_size=5, padding=2 * dilation, dilation=dilation, bias=False)
        self.b7 = nn.Conv1d(in_ch, b_rem, kernel_size=7, padding=3 * dilation, dilation=dilation, bias=False)
        self.bn = nn.BatchNorm1d(out_ch)
        self.se = SEBlock1D(out_ch)
        self.shortcut = nn.Identity() if in_ch == out_ch else nn.Sequential(
            nn.Conv1d(in_ch, out_ch, kernel_size=1, bias=False),
            nn.BatchNorm1d(out_ch),
        )

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        out = torch.cat([self.b3(x), self.b5(x), self.b7(x)], dim=1)
        out = self.se(F.relu(self.bn(out), inplace=True))
        return F.relu(out + self.shortcut(x), inplace=True)


class GaitNetMultiScaleCNN(nn.Module):
    """Ablation C: Multi-scale dilated ResConv1D + SE (no BiGRU), isolates temporal RNN gain."""

    def __init__(
        self,
        in_channels: int = 6,
        num_classes: int = NUM_CLASSES,
        tail_frames: int = 5,
        dropout: float = 0.25,
    ) -> None:
        super().__init__()
        self.stem = MultiScaleResBlock1D(in_channels, 64, dilation=1)
        self.stage2 = MultiScaleResBlock1D(64, 128, dilation=2)
        self.head = MultiTaskGaitHead(128, num_classes=num_classes, tail_frames=tail_frames, dropout=dropout)

    def forward(self, x: torch.Tensor) -> Tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
        feat = self.stage2(self.stem(x))
        return self.head(feat)


class GaitNetMultiScaleResBiGRU(nn.Module):
    """V5 Tuned Deployment Architecture: Multi-scale dilated ResConv1D + SE + BiGRU + Dual Heads.

    Balances high cross-subject (LOSO) accuracy on sharp foot-strikes & start-stop transitions
    with compact parameter footprint (~250K params) for sub-millisecond real-time inference.
    """

    def __init__(
        self,
        in_channels: int = 6,
        num_classes: int = NUM_CLASSES,
        tail_frames: int = 6,
        gru_hidden: int = 64,
        dropout: float = 0.25,
    ) -> None:
        super().__init__()
        self.stem = MultiScaleResBlock1D(in_channels, 64, dilation=1)
        self.stage2 = MultiScaleResBlock1D(64, 128, dilation=2)
        self.gru = nn.GRU(
            input_size=128,
            hidden_size=gru_hidden,
            num_layers=1,
            batch_first=True,
            bidirectional=True,
        )
        self.norm = nn.BatchNorm1d(gru_hidden * 2)
        self.head = MultiTaskGaitHead(
            gru_hidden * 2, num_classes=num_classes, tail_frames=tail_frames, dropout=dropout
        )

    def forward(self, x: torch.Tensor) -> Tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
        feat = self.stage2(self.stem(x))        # (B, 128, T)
        seq = feat.transpose(1, 2)              # (B, T, 128)
        rnn_out, _ = self.gru(seq)              # (B, T, 128)
        rnn_feat = self.norm(rnn_out.transpose(1, 2).contiguous())
        fused = F.relu(feat + rnn_feat, inplace=True)
        return self.head(fused)


def create_model(
    arch: str,
    in_channels: int = 6,
    num_classes: int = NUM_CLASSES,
    tail_frames: int = 5,
    dropout: float = 0.25,
) -> nn.Module:
    key = arch.lower().strip()
    if key in ("cnn1d_plain", "ablation_a", "ablation_a_cnn"):
        return GaitNet1DCNN(in_channels=in_channels, num_classes=num_classes, tail_frames=tail_frames, dropout=dropout, use_se=False)
    if key in ("cnn1d", "v2", "v3", "v2_cnn1d", "v3_cnn1d", "ablation_b", "ablation_b_cnn_se"):
        return GaitNet1DCNN(in_channels=in_channels, num_classes=num_classes, tail_frames=tail_frames, dropout=dropout, use_se=True)
    if key in ("multiscale_cnn", "ablation_c", "ablation_c_mscnn_se"):
        return GaitNetMultiScaleCNN(in_channels=in_channels, num_classes=num_classes, tail_frames=tail_frames, dropout=dropout)
    if key in ("cnn_lstm", "v4", "v4_cnn_lstm"):
        return GaitNetCNNLSTM(in_channels=in_channels, num_classes=num_classes, tail_frames=tail_frames, dropout=dropout)
    if key in ("multiscale_bigru", "v5", "v5_multiscale_bigru", "ablation_d", "ablation_e", "ablation_f"):
        return GaitNetMultiScaleResBiGRU(in_channels=in_channels, num_classes=num_classes, tail_frames=tail_frames, dropout=dropout)
    raise ValueError(f"Unknown gait model architecture: {arch}")


def count_parameters(model: nn.Module) -> int:
    return sum(p.numel() for p in model.parameters() if p.requires_grad)

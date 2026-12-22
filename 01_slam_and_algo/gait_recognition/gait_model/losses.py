"""Multi-task loss for simultaneous 7-class gait classification, tail step detection, and heatmap supervision."""

from typing import Optional, Tuple
import torch
import torch.nn as nn
import torch.nn.functional as F


class MultiTaskGaitLoss(nn.Module):
    """Combines class-balanced label-smoothed CE + pos-weighted step-event BCE + frame heatmap BCE."""

    def __init__(
        self,
        class_weights: Optional[torch.Tensor] = None,
        label_smoothing: float = 0.05,
        step_loss_weight: float = 1.8,
        step_pos_weight: float = 3.5,
        heatmap_loss_weight: float = 2.2,
    ) -> None:
        super().__init__()
        self.register_buffer("class_weights", class_weights if class_weights is not None else None)
        self.label_smoothing = label_smoothing
        self.step_loss_weight = float(step_loss_weight)
        self.register_buffer("step_pos_weight", torch.tensor([step_pos_weight], dtype=torch.float32))
        self.heatmap_loss_weight = float(heatmap_loss_weight)

    def forward(
        self,
        act_logits: torch.Tensor,
        step_logit: torch.Tensor,
        hm_logits: torch.Tensor,
        y_act: torch.Tensor,
        y_step: torch.Tensor,
        y_hm: torch.Tensor,
    ) -> Tuple[torch.Tensor, float, float, float]:
        loss_act = F.cross_entropy(
            act_logits,
            y_act,
            weight=self.class_weights,
            label_smoothing=self.label_smoothing,
        )
        loss_step = F.binary_cross_entropy_with_logits(
            step_logit,
            y_step,
            pos_weight=self.step_pos_weight,
        )
        hm_weight = 1.0 + 4.0 * y_hm
        loss_hm = (
            F.binary_cross_entropy_with_logits(hm_logits, y_hm, reduction="none") * hm_weight
        ).mean()

        total = loss_act + self.step_loss_weight * loss_step + self.heatmap_loss_weight * loss_hm
        return total, float(loss_act.item()), float(loss_step.item()), float(loss_hm.item())

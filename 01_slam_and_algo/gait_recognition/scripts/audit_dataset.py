"""Dataset quality auditing & 4-subject collection progress report generator."""

import argparse
import json
from pathlib import Path
import sys
import pandas as pd

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from gait_model.constants import ACTIVITIES, ACTIVITY_CN
from gait_model.dataset import audit_raw_dataframe


def load_raw_csv_dir(data_dir: Path) -> pd.DataFrame:
    csvs = sorted(data_dir.rglob("*.csv"))
    if not csvs:
        raise SystemExit(f"在 {data_dir} 下未找到任何 CSV 数据文件。")
    parts = [pd.read_csv(p) for p in csvs]
    return pd.concat(parts, ignore_index=True)


def write_audit_markdown(report: dict, targets: dict, md_path: Path, data_source_tag: str) -> None:
    lines = [
        f"# 步态数据集质量审计报告（{data_source_tag}）",
        "",
        f"- **总样本帧数**：`{report['total_rows']}`",
        f"- **受试者列表**：`{', '.join(report['subjects'])}`（共 {len(report['subjects'])} 人）",
        f"- **录制片段数**：`{report['sessions']}`",
        f"- **已标注总步数 (`step_marker > 0`)**：`{report.get('total_annotated_steps', 0)}`",
        f"- **重复时间戳数量**：`{report.get('duplicate_timestamp_count', 0)}`",
        f"- **四元数模长异常比例**：`{report['quat_norm_anomaly_ratio'] * 100:.2f}%`",
        f"- **审计结论**：`{'PASS' if report['passed'] else 'FAIL'}`",
        "",
    ]
    if report.get("errors"):
        lines.append("## 严重错误（阻塞训练/评估）")
        for e in report["errors"]:
            lines.append(f"- ❌ {e}")
        lines.append("")

    if report.get("warnings"):
        lines.append("## 告警项")
        for w in report["warnings"]:
            lines.append(f"- ⚠️ {w}")
        lines.append("")

    if report.get("stepping_sessions_missing_markers"):
        lines.append("## 缺失落脚标注的行走片段")
        for s in report["stepping_sessions_missing_markers"]:
            lines.append(f"- `{s}`")
        lines.append("")

    lines.append("## 各受试者 × 动作采集进度与统计")
    lines.append("")
    lines.append("| 受试者 | 动作 | 帧数 | 标注步数 | 时长 (s) | 目标要求 |")
    lines.append("|---|---|---:|---:|---:|---|")
    for subj, acts in report["per_subject_activity_summary"].items():
        for act in ACTIVITIES:
            st = acts.get(act, {"rows": 0, "steps": 0, "duration_sec": 0.0})
            tgt = targets.get(act, {})
            tgt_txt = f"{tgt.get('target', '-')} {tgt.get('unit', '')}"
            lines.append(
                f"| {subj} | `{act}` ({ACTIVITY_CN[act]}) | {st['rows']} | {st['steps']} | {st['duration_sec']:.1f} | {tgt_txt} |"
            )
    lines.append("")

    if report.get("session_rate_stats"):
        lines.append("## 片段采样率与时间戳健康检查")
        lines.append("")
        lines.append("| 受试者 | 片段 ID | 帧数 | 时长 (s) | 估算 Hz | 重复时间戳 | 倒序时间戳 | 最大间隔 (ms) |")
        lines.append("|---|---|---:|---:|---:|---:|---:|---:|")
        for st in report["session_rate_stats"]:
            lines.append(
                f"| {st['subject_id']} | `{st['session_id']}` | {st['rows']} | {st['duration_sec']:.2f} | "
                f"{st['est_hz']:.1f} | {st['duplicate_stamps']} | {st['backward_stamps']} | {st['max_gap_ms']:.1f} |"
            )
        lines.append("")

    md_path.write_text("\n".join(lines), encoding="utf-8")


def main() -> None:
    ap = argparse.ArgumentParser(description="审计原始 JY61P CSV 数据质量并生成 Markdown/JSON 报告")
    ap.add_argument("--data-dir", required=True)
    ap.add_argument("--config", default=str(ROOT / "configs" / "default_config.json"))
    ap.add_argument("--out-dir", default=str(ROOT / "outputs" / "audit"))
    args = ap.parse_args()

    cfg = json.loads(Path(args.config).read_text(encoding="utf-8"))
    df = load_raw_csv_dir(Path(args.data_dir))
    report = audit_raw_dataframe(df)

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "dataset_audit_report.json").write_text(
        json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8"
    )
    write_audit_markdown(
        report,
        cfg.get("collection_targets_per_subject", {}),
        out_dir / "dataset_audit_report.md",
        data_source_tag=f"Real CSV: {args.data_dir}",
    )
    print(
        f"[AUDIT] passed={report['passed']} rows={report['total_rows']} "
        f"steps={report.get('total_annotated_steps', 0)} dup_ts={report.get('duplicate_timestamp_count', 0)} "
        f"subjects={report['subjects']}"
    )
    if report.get("errors"):
        for e in report["errors"]:
            print(f"  [ERROR] {e}")
    print(f"[AUDIT] report saved to {out_dir / 'dataset_audit_report.md'}")


if __name__ == "__main__":
    main()

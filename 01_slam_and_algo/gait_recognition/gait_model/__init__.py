"""PathGuard 步态识别与计步深度学习核心包（面向腰部 JY61P 六轴 IMU）."""

from .constants import (
    ACTIVITIES,
    ACTIVITY_TO_ID,
    ID_TO_ACTIVITY,
    NUM_CLASSES,
    RAW_CSV_COLUMNS,
)

__all__ = [
    "ACTIVITIES",
    "ACTIVITY_TO_ID",
    "ID_TO_ACTIVITY",
    "NUM_CLASSES",
    "RAW_CSV_COLUMNS",
]

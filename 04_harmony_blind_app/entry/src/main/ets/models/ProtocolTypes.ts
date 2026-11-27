/**
 * @file ProtocolTypes.ts
 * @brief 成员 4 (鸿蒙 ArkTS) 与 成员 3 (Qt 中转中心 WebSocket :9001) 完整通信类型契约
 * @note 对应契约文档: contracts/04_harmony_websocket_protocol.md
 */

export interface PoiItem {
  id: string;
  name: string;
  xM: number;
  yM: number;
}

export interface MapMetaPayload {
  widthPx: number;
  heightPx: number;
  resolutionM: number;
  originXM: number;
  originYM: number;
}

/** [下行 1] 场景与底图同步帧 (含 Base64 PNG 底图供鸿蒙 Image 组件直接显示) */
export interface SceneMetaFrame {
  type: 'scene_meta';
  sceneId: string;
  sceneName: string;
  mapInfo: MapMetaPayload;
  mapPngBase64: string;
  pois: PoiItem[];
}

export type VibrationMode = 'none' | 'pulse_notice' | 'avoid_left' | 'avoid_right' | 'stop_danger';

export interface TtsDirective {
  eventId: number;
  speakNow: boolean;
  priority: 'normal' | 'urgent';
  text: string;
}

/** [下行 2] 实时定位、规划路线、临时障碍物、障碍距离与语音/震动指令帧 */
export interface NavStateFrame {
  type: 'nav_state';
  timestampMs: number;
  pose: {
    xM: number;
    yM: number;
    yawDeg: number;
    stepCount: number;
  };
  obstacle: {
    frontDistM: number;
    alertLevel: 0 | 1 | 2 | 3;
  };
  navigation: {
    status: 'idle' | 'navigating' | 'replanning' | 'arrived' | 'blocked';
    goalName: string;
    remainDistM: number;
    pathPoints: [number, number][];
    tempObstacles: [number, number][];
    tts: TtsDirective;
    vibrationMode: VibrationMode;
  };
}

export type ServerDownlinkFrame = SceneMetaFrame | NavStateFrame;

/** [上行 1] 助盲交互控制指令帧 */
export interface ClientCmdFrame {
  type: 'cmd';
  action: 'set_destination' | 'calibrate_origin' | 'cancel_navigation';
  payload: Record<string, string | number>;
}

/** [上行 2] 0成本定位备选方案：鸿蒙手机自带 IMU 实时上传帧 (50Hz) */
export interface PhoneImuUploadFrame {
  type: 'phone_imu';
  ts: number;
  /** 三轴加速度 (已除以 9.80665 换算为 g) */
  ax: number;
  ay: number;
  az: number;
  /** Z 轴角速度 (deg/s) */
  gz: number;
  /** 手机姿态欧拉角 (deg) */
  r: number;
  p: number;
  y: number;
}

export function worldToGridPixel(xM: number, yM: number, mapInfo: MapMetaPayload): { col: number; row: number } {
  return {
    col: Math.floor((xM - mapInfo.originXM) / mapInfo.resolutionM),
    row: mapInfo.heightPx - 1 - Math.floor((yM - mapInfo.originYM) / mapInfo.resolutionM)
  };
}
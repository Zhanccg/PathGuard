/**
 * @file ProtocolTypes.ts
 * @brief 鸿蒙移动端 (HarmonyOS ArkTS) 与 PC 中心端 WebSocket 9001 强类型通信契约
 * @note 对应契约文档: contracts/04_harmony_websocket_protocol.md (成员 C & 成员 D 共同遵守)
 */

/** 无障碍语义目的地项 */
export interface PoiItem {
  id: string;
  name: string;
  category: 'facility' | 'room' | 'restroom' | string;
  xM: number;
  yM: number;
}

/** 地图栅格几何元数据 */
export interface MapMetaPayload {
  widthPx: number;
  heightPx: number;
  resolutionM: number;
  originXM: number;
  originYM: number;
}

/** [下行帧 1] 连接建立或切换场景时 PC 下发的场景元数据 */
export interface SceneMetaFrame {
  type: 'scene_meta';
  sceneId: string;
  sceneName: string;
  mapInfo: MapMetaPayload;
  pois: PoiItem[];
}

/** 导航运行状态枚举 */
export type NavStatus = 'idle' | 'navigating' | 'replanning' | 'arrived' | 'blocked';

/** 线性马达多模态震动模式 */
export type VibrationMode =
  | 'none'
  | 'pulse_notice'
  | 'avoid_left'
  | 'avoid_right'
  | 'stop_danger';

/** TTS 语音播报指令载荷 */
export interface TtsDirective {
  /** 单调递增事件 ID，仅当 eventId > 本地 lastSpokenEventId 且 speakNow 为 true 时播报 */
  eventId: number;
  speakNow: boolean;
  /** urgent 优先级须立即调用 tts.stop() 打断当前普通播报并插播 */
  priority: 'normal' | 'urgent';
  text: string;
}

/** [下行帧 2] PC 实时推送的位姿、路径与避障状态帧 (常规 10Hz，突发重规划时 0ms 立即推送) */
export interface NavStateFrame {
  type: 'nav_state';
  timestampMs: number;
  caneOnline: boolean;
  pose: {
    xM: number;
    yM: number;
    walkYawDeg: number;
    caneYawDeg: number;
    stepCount: number;
  };
  radar: {
    horizDistM: number;
    /** 0=安全, 1=注意(<=2m), 2=重规划绕行(<=1.5m), 3=紧急刹停(<=0.5m) */
    alertLevel: 0 | 1 | 2 | 3;
  };
  navigation: {
    status: NavStatus;
    goalName: string;
    remainDistM: number;
    /** 稀疏路标世界物理坐标序列 [[xM, yM], ...] */
    pathPoints: [number, number][];
    /** 活跃突发临时障碍物世界物理坐标列表 [[xM, yM], ...] */
    tempObstacles: [number, number][];
    tts: TtsDirective;
    vibrationMode: VibrationMode;
  };
}

export type ServerDownlinkFrame = SceneMetaFrame | NavStateFrame;

/** [上行帧] 鸿蒙手机发往 PC 中心的交互控制指令 */
export type ClientCommandAction =
  | 'set_destination'
  | 'calibrate_origin'
  | 'cancel_navigation'
  | 'repeat_tts';

export interface SetDestinationPayload {
  poiId: string;
  poiName: string;
  targetXM: number;
  targetYM: number;
}

export interface ClientCommandFrame {
  type: 'cmd';
  action: ClientCommandAction;
  payload: SetDestinationPayload | Record<string, never>;
}

/**
 * 世界物理坐标 (m) 转鸿蒙 Canvas 栅格像素坐标 (col, row) 标准工具函数
 * 确保与 PC 大屏渲染完全一致，杜绝 Y 轴上下颠倒！
 */
export function worldToGridPixel(
  xM: number,
  yM: number,
  mapInfo: MapMetaPayload
): { col: number; row: number } {
  const col = Math.floor((xM - mapInfo.originXM) / mapInfo.resolutionM);
  const row = mapInfo.heightPx - 1 - Math.floor((yM - mapInfo.originYM) / mapInfo.resolutionM);
  return { col, row };
}

/**
 * @file Index.ets
 * @brief 鸿蒙随身无障碍交互主页：上半屏同步沙盘 + 下半屏高对比度超大盲操按钮 (成员 D 负责实现)
 * @note 对接契约: contracts/04_harmony_websocket_protocol.md & models/ProtocolTypes.ts
 */
import { PoiItem, NavStateFrame } from '../models/ProtocolTypes';

@Entry
@Component
struct Index {
  @State connected: boolean = false;
  @State statusBanner: string = '等待连接 PathGuard 计算中心...';
  @State poiList: PoiItem[] = [];

  build() {
    Column() {
      Text(this.statusBanner)
        .fontSize(24)
        .fontWeight(FontWeight.Bold)
        .fontColor('#FACC15')
        .padding(16)
      // TODO(成员 D): 挂载 MiniMapCanvas 组件与高对比度无障碍 POI 网格大按钮
    }
    .width('100%')
    .height('100%')
    .backgroundColor('#000000')
  }
}
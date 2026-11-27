/**
 * @file Index.ets
 * @brief 成员 4 负责：鸿蒙移动端同步显示地图/路线/障碍物距离 + 无障碍大按钮盲操界面
 */
import { PoiItem } from '../models/ProtocolTypes';

@Entry
@Component
struct Index {
  @State statusText: string = 'PathGuard 助盲导航待连接';
  @State pois: PoiItem[] = [];

  build() {
    Column() {
      Text(this.statusText).fontSize(24).fontColor('#FACC15').padding(16)
    }.width('100%').height('100%').backgroundColor('#000000')
  }
}
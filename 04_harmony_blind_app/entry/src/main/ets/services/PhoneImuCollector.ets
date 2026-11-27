/**
 * @file PhoneImuCollector.ets
 * @brief 成员 4 备选0成本定位方案：调用 @ohos.sensor 采集手机自带加速度计/陀螺仪并封装为 PhoneImuUploadFrame 上传
 */
import { PhoneImuUploadFrame } from '../models/ProtocolTypes';

export class PhoneImuCollector {
  // TODO(成员 4): 监听 sensor.SensorId.ACCELEROMETER / GYROSCOPE / ORIENTATION，按 50Hz 发送 phone_imu JSON
}
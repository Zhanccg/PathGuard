/**
 * @file WsSyncClient.ets
 * @brief WebSocket (:9001) 自动重连客户端，分发 SceneMetaFrame 与 NavStateFrame (成员 D 维护)
 */
import { ClientCommandFrame, ServerDownlinkFrame } from '../models/ProtocolTypes';

export class WsSyncClient {
  // TODO(成员 D): 使用 @ohos.net.webSocket 连接 ws://<pcIp>:9001，处理下行帧并发送 ClientCommandFrame
}
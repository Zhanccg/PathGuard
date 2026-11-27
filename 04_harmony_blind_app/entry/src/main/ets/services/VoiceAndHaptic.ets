/**
 * @file VoiceAndHaptic.ets
 * @brief 成员 4 助盲核心交互：TTS 语音播报（如“前方1.5米有障碍物，请向右绕行”）与分级马达震动提示
 */
import { TtsDirective, VibrationMode } from '../models/ProtocolTypes';

export class VoiceAndHaptic {
  private lastEventId: number = -1;
  public onGuidance(tts: TtsDirective, vib: VibrationMode): void {
    if (tts.speakNow && tts.eventId > this.lastEventId) {
      this.lastEventId = tts.eventId;
      // TODO(成员 4): urgent 时打断旧播报并调用 @ohos.multimedia.tts 朗读 tts.text
    }
    if (vib !== 'none') {
      // TODO(成员 4): 调用 @ohos.vibrator 执行分级震动提示
    }
  }
}
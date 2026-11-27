/**
 * @file TtsAnnouncer.ets
 * @brief 分优先级语音合成播报引擎：支持 eventId 去重与 urgent 紧急避障立即抢占打断 (成员 D 维护)
 */
import { TtsDirective } from '../models/ProtocolTypes';

export class TtsAnnouncer {
  private lastSpokenEventId: number = -1;

  public handleDirective(tts: TtsDirective): void {
    if (!tts.speakNow || tts.eventId <= this.lastSpokenEventId) {
      return;
    }
    this.lastSpokenEventId = tts.eventId;
    // TODO(成员 D): 若 tts.priority === 'urgent'，先调用 textToSpeechEngine.stop() 再朗读 tts.text
  }
}
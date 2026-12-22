param([string]$B64)
Add-Type -AssemblyName System.Speech
$text = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($B64))
$s = New-Object System.Speech.Synthesis.SpeechSynthesizer
try {
    $zh = $s.GetInstalledVoices() | Where-Object { $_.VoiceInfo.Culture.Name -like 'zh*' } | Select-Object -First 1
    if ($zh) { $s.SelectVoice($zh.VoiceInfo.Name) }
} catch {}
$s.Rate = 1
$s.Volume = 100
$s.Speak($text)
$s.Dispose()

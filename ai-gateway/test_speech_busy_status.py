import sys,unittest,urllib.error
from unittest.mock import Mock,patch
sys.path.insert(0,'D:/iot-lab/ai-gateway')
import speech

class SpeechBusyStatusTests(unittest.TestCase):
    def test_busy_status_is_reported_once_then_audio_recovers(self):
        service=object.__new__(speech.SpeechService)
        service._check_cancelled=Mock();service.report=Mock();service.jobs={}
        attempts=[]
        def stream(*args):
            attempts.append(1)
            if len(attempts)<3:raise urllib.error.HTTPError('local',429,'busy',{},None)
            yield b'12'
        with patch.object(speech.local_tts,'stream_synthesize',stream),patch.object(speech.time,'sleep'):
            self.assertEqual(list(service._local_stream('hello','calm','d','r')),[b'12'])
        service.report.assert_called_once_with('d','r','synthesizing','语音服务繁忙，正在等待…')

if __name__=='__main__':unittest.main()

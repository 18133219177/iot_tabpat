import tempfile,unittest,json,threading
from pathlib import Path
from unittest.mock import Mock,patch
from voice_settings import VoiceSettings
import gateway

class VoiceSettingsTests(unittest.TestCase):
    def test_reload_and_device_isolation(self):
        with tempfile.TemporaryDirectory() as d:
            path=Path(d)/'voices.json';s=VoiceSettings(path)
            self.assertEqual(s.get('a'),'calm')
            s.set('a','gentle');s.set('b','happy')
            restored=VoiceSettings(path)
            self.assertEqual(restored.get('a'),'gentle');self.assertEqual(restored.get('b'),'happy')
            with self.assertRaises(ValueError):s.set('a','auto')

    def test_failed_write_does_not_change_live_value(self):
        with tempfile.TemporaryDirectory() as d:
            s=VoiceSettings(Path(d)/'voices.json');s.set('a','calm')
            with patch('voice_settings.os.replace',side_effect=OSError('disk')):
                with self.assertRaises(OSError):s.set('a','happy')
            self.assertEqual(s.get('a'),'calm')

    def test_settings_request_has_no_speech_or_llm(self):
        with tempfile.TemporaryDirectory() as d:
            g=object.__new__(gateway.AiGateway);g.voice_settings=VoiceSettings(Path(d)/'v.json')
            g.client=Mock();g.speech=Mock();g._run_llm_turn=Mock()
            g._handle_ai_request('a',json.dumps({'action':'set_voice_style','req_id':'s','speech_tone':'gentle'}))
            self.assertEqual(g.voice_settings.get('a'),'gentle')
            ack=json.loads(g.client.publish.call_args.args[1]);self.assertEqual(ack['status'],'voice_settings')
            self.assertEqual(ack['speech_tone'],'gentle');self.assertTrue(ack['ok'])
            g.speech.submit.assert_not_called();g._run_llm_turn.assert_not_called()

    def test_microphone_uses_persisted_selection(self):
        with tempfile.TemporaryDirectory() as d:
            g=object.__new__(gateway.AiGateway);g.voice_settings=VoiceSettings(Path(d)/'v.json')
            g.voice_settings.set('a','gentle');g._publish_res=Mock();g._handle_ai_request=Mock()
            g._on_mic_utterance('a',123,'hello')
            self.assertEqual(json.loads(g._handle_ai_request.call_args.args[1])['speech_tone'],'gentle')

if __name__=='__main__':unittest.main()

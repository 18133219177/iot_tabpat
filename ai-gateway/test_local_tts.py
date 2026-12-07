import io
import os
import unittest
from unittest.mock import patch, Mock
import threading
import local_tts
import gateway

class Response(io.BytesIO):
    def __init__(self, data, kind='application/octet-stream', length=None):
        super().__init__(data)
        self.headers = {'Content-Type':kind, 'Content-Length':str(len(data) if length is None else length)}

class LocalTests(unittest.TestCase):
    def test_request_publishes_clean_reply_and_speaks_selected_tone(self):
        gw = object.__new__(gateway.AiGateway)
        gw.lock = threading.Lock()
        gw.seen_requests = {}
        gw.voice_styles = {'abc':'happy'}
        gw._publish_res = Mock()
        gw.speech = Mock()
        gw._run_llm_turn = Mock(return_value=('[tone:gentle]你好', []))
        with patch.object(gateway, 'AI_API_KEY', 'test'), patch.dict(os.environ, {'TTS_STYLE':'calm'}):
            gw._handle_ai_request('abc', '{"req_id":"test","text":"hello"}')
        gw._publish_res.assert_called_with('abc','test','done',reply='你好',actions=[])
        gw.speech.submit.assert_called_once_with('abc','test','你好',tone='happy')
    def test_app_tone_overrides_model_and_chat_style(self):
        for selected in ('calm', 'happy', 'gentle'):
            gw = object.__new__(gateway.AiGateway)
            gw.lock = threading.Lock();gw.seen_requests = {}
            gw.voice_styles = {'abc':'happy'}
            gw._publish_res = Mock();gw.speech = Mock()
            gw._run_llm_turn = Mock(return_value=('[tone:gentle]Hello', []))
            with patch.object(gateway, 'AI_API_KEY', 'test'):
                gw._handle_ai_request('abc', __import__('json').dumps({'req_id':selected,'text':'hello','speech_tone':selected}))
            gw.speech.submit.assert_called_once_with('abc',selected,'Hello',tone=selected)

    def test_manual_chat_style(self):
        gw = object.__new__(gateway.AiGateway)
        gw.voice_styles = {}
        gw._execute_tool('abc', 'set_speech_style', {'style':'happy'})
        self.assertEqual(gw.voice_styles['abc'], 'happy')
        gw._execute_tool('abc', 'set_speech_style', {'style':'auto'})
        self.assertEqual(gw.voice_styles['abc'], 'auto')
        with self.assertRaises(ValueError):
            gw._execute_tool('abc', 'set_speech_style', {'style':'invalid'})
    def test_mid_reply_labels_never_switch_tone_or_leak(self):
        self.assertEqual(local_tts.extract_tone('[tone:happy]Great.[tone:gentle]Keep going.'), ('Great.Keep going.','happy'))

    def test_tone_metadata(self):
        self.assertEqual(local_tts.extract_tone('[tone:happy] 太好了！'), ('太好了！', 'happy'))
        self.assertEqual(local_tts.extract_tone('[tone:evil]你好'), ('你好', 'calm'))
        self.assertEqual(local_tts.extract_tone('你好'), ('你好', 'calm'))
        self.assertEqual(local_tts.extract_tone('[tone:happy][tone:gentle]你好'), ('你好','happy'))
        self.assertEqual(local_tts.extract_tone('[tone:]你好'), ('你好','calm'))
        self.assertTrue(local_tts.extract_tone('[tone:happy]')[0])
    def test_offline_style_does_not_control_lights(self):
        gw = object.__new__(gateway.AiGateway)
        gw.voice_styles = {}
        for text, expected in [('说话语气柔和一点','gentle'),('语气改回自动','auto')]:
            reply, actions = gw._run_local_turn('abc', text)
            self.assertEqual(gw.voice_styles['abc'], expected)
    def test_explicit_style_overrides_default(self):
        with patch.dict(os.environ, {'TTS_STYLE':'calm'}):
            self.assertEqual(local_tts.resolve_tone('gentle', 'happy'), 'happy')
            self.assertEqual(local_tts.resolve_tone('gentle', 'auto'), 'gentle')
    def test_manual_override(self):
        with patch.dict(os.environ, {'TTS_STYLE':'calm'}):
            self.assertEqual(local_tts.resolve_tone('happy'), 'calm')
        with patch.dict(os.environ, {'TTS_STYLE':'auto'}):
            self.assertEqual(local_tts.resolve_tone('happy'), 'happy')
    def test_pcm_and_invalid_response(self):
        for data in (b'', b'x', b'xx' * 720001):
            with patch('urllib.request.urlopen', return_value=Response(data)):
                with self.assertRaises(ValueError): local_tts.synthesize('你好')
        with patch('urllib.request.urlopen', return_value=Response(b'\x00\x00'*100)):
            self.assertEqual(len(local_tts.synthesize('你好')), 200)
    def test_content_type_and_truncation(self):
        for response in (Response(b'{}','application/json'), Response(b'xx',length=4)):
            with patch('urllib.request.urlopen', return_value=response):
                with self.assertRaises(ValueError): local_tts.synthesize('你好')
    def test_input_limit(self):
        for text in ('', 'x'*121):
            with self.assertRaises(ValueError): local_tts.synthesize(text)

if __name__ == '__main__': unittest.main()

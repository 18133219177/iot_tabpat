import base64
import io
import json
import unittest
import doubao_tts
import speech

def event(code=0, data=None):
    return ('data: '+json.dumps(dict(code=code,data=data))+'\n\n').encode()

class DoubaoTest(unittest.TestCase):
    def test_newlines_and_punctuation_do_not_become_empty_speech(self):
        text='好的。\n下一句！！\n最后一句。'
        parts=speech.split_utterance(text)
        self.assertEqual(text,''.join(parts))
        self.assertTrue(all(any(c.isalnum() for c in p) for p in parts))

    def test_decimal_across_length_boundary_is_preserved(self):
        parts=speech.split_utterance('甲'*37+'30.7°C，正常。')
        self.assertTrue(any('30.7' in p for p in parts))

    def test_audio_requires_success_terminator(self):
        pcm=b'\x01\x00'*100
        audio=event(data=base64.b64encode(pcm).decode())
        self.assertEqual(pcm,doubao_tts.read_audio(io.BytesIO(audio+event(20000000))))
        with self.assertRaises(RuntimeError): doubao_tts.read_audio(io.BytesIO(audio))

    def test_reject_error_and_wrong_shape_and_bad_base64(self):
        for raw in (event(45000000),b'data: []\n\n',event(data='!@#')):
            with self.assertRaises((RuntimeError,ValueError)): doubao_tts.read_audio(io.BytesIO(raw))

    def test_text_split_preserves_decimal_and_all_text(self):
        text='室内温度30.7°C，湿度56.4%，空气良好。今天可以开窗通风！'
        parts=speech.split_utterance(text)
        self.assertEqual(text,''.join(parts))
        self.assertTrue(any('30.7' in p for p in parts))
        self.assertTrue(all(len(p)<=40 for p in parts))
        self.assertLess(len(parts[0]),len(text))

    def test_long_unpunctuated_text_is_bounded(self):
        text='你好世界'*40
        parts=speech.split_utterance(text)
        self.assertEqual(text,''.join(parts))
        self.assertTrue(all(len(p)<=40 for p in parts))

    def test_packet_window_does_not_wait_after_each_packet(self):
        operations=[]
        class Info:
            def wait_for_publish(self,timeout): operations.append('wait')
            def is_published(self): return True
        class Client:
            def publish(self,*args,**kwargs):
                operations.append('send');return Info()
        speech.publish_audio(Client(),'topic',b'\x01\x00'*20000,42)
        self.assertEqual(['send']*4,operations[:4])
        self.assertEqual(5,operations.count('send'))
        self.assertEqual(5,operations.count('wait'))

if __name__=='__main__': unittest.main()

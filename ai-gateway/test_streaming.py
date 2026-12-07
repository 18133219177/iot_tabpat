import io,struct,unittest,zlib
from unittest.mock import patch
import local_tts
import stream_transport as st
import speech
import threading,time,json

class Info:
    def wait_for_publish(self,timeout): pass
    def is_published(self): return True

class Client:
    def __init__(self,service): self.service=service;self.frames=[]
    def publish(self,topic,payload,**kwargs):
        self.frames.append(payload)
        magic,id,offset,flags,crc=struct.unpack('<4sIIII',payload[:20])
        if flags in (1,2):
            self.service.on_status('dev',json.dumps({'transfer_id':id,'status':'done' if flags==1 else 'error'}))
        return Info()

class Response(io.BytesIO):
    headers={'Content-Type':'application/x-iotlab-pcm-stream'}

def frame(data): return struct.pack('<I',len(data))+data

class StreamingTest(unittest.TestCase):
    def test_auto_avoids_stream_buffer_for_tiny_replies(self):
        self.assertFalse(st.enabled('auto',['好的，收到啦。']))
        self.assertTrue(st.enabled('auto',['你好，我是你的桌面小伙伴。']))
        self.assertTrue(st.enabled('auto',['字'*29]))
        self.assertTrue(st.enabled('1',['你好']))
        self.assertFalse(st.enabled('0',['字'*100]))
    def test_stream_parts_avoids_comma_splits_under_100_chars(self):
        s = '现在室内二十八点五度，湿度百分之五十，空气质量良好，我已经帮你切换到赛博朋克模式啦！'
        self.assertEqual(st.stream_parts(s), [s])
        long_text = '今天天气真不错。' * 16
        chunks = st.stream_parts(long_text, max_chars=50)
        self.assertTrue(len(chunks) >= 2 and all(len(c) <= 50 for c in chunks))
    def test_credit_limit_waits_and_resumes(self):
        s=self.service();result=[]
        def generate(*args): yield b'12'*80000
        with patch.object(local_tts,'stream_synthesize',generate):
            t=threading.Thread(target=lambda:result.append(s._stream_reply('dev','req',['hello'],'calm',time.monotonic())))
            t.start()
            deadline=time.monotonic()+2
            while len(s.client.frames)<16 and time.monotonic()<deadline: time.sleep(.005)
            self.assertEqual(len(s.client.frames),16)
            self.assertTrue(t.is_alive())
            s.on_status('dev',json.dumps({'transfer_id':s.active['id'],'status':'progress','played_bytes':32000}))
            t.join(2)
        self.assertFalse(t.is_alive());self.assertEqual(result,[True])
        self.assertEqual(len(s.client.frames),21)
    def test_device_error_during_credit_wait_cancels(self):
        s=self.service();errors=[]
        def generate(*args): yield b'12'*80000
        def run():
            try:s._stream_reply('dev','req',['hello'],'calm',time.monotonic())
            except RuntimeError as e:errors.append(str(e))
        with patch.object(local_tts,'stream_synthesize',generate):
            t=threading.Thread(target=run);t.start()
            deadline=time.monotonic()+2
            while len(s.client.frames)<16 and time.monotonic()<deadline:time.sleep(.005)
            s.on_status('dev',json.dumps({'transfer_id':s.active['id'],'status':'error','detail':'crc_error'}))
            t.join(2)
        self.assertFalse(t.is_alive());self.assertEqual(errors,['crc_error'])
        self.assertEqual(len(s.client.frames),17)
        self.assertEqual(struct.unpack('<4sIIII',s.client.frames[-1])[3],2)
    def service(self):
        s=object.__new__(speech.SpeechService);s.lock=threading.RLock();s.report=lambda *args:None
        s.active=None;s.client=Client(s);return s
    def test_all_parts_keep_one_reply_tone(self):
        s=self.service();calls=[]
        def generate(text,tone):
            calls.append((text,tone));yield b'12'*100
        with patch.object(local_tts,'stream_synthesize',generate):
            self.assertTrue(s._stream_reply('dev','req',['Great.','Keep going.'],'happy',time.monotonic()))
        self.assertEqual(calls,[('Great.','happy'),('Keep going.','happy')])

    def test_gateway_forwards_before_generator_finishes(self):
        s=self.service()
        def generate(*args):
            yield b'12'*8000
            self.assertEqual(len(s.client.frames),2)
            yield b'34'*100
        with patch.object(local_tts,'stream_synthesize',generate):
            self.assertTrue(s._stream_reply('dev','req',['hello'],'calm',time.monotonic()))
        self.assertEqual(struct.unpack('<4sIIII',s.client.frames[-1])[3],1)
    def test_partial_error_cancels_never_falls_back(self):
        s=self.service()
        def generate(*args):
            yield b'12'*8000
            raise ValueError('truncated')
        with patch.object(local_tts,'stream_synthesize',generate):
            with self.assertRaises(ValueError): s._stream_reply('dev','req',['hello'],'calm',time.monotonic())
        self.assertEqual(struct.unpack('<4sIIII',s.client.frames[-1])[3],2)
    def test_initial_error_allows_fallback(self):
        s=self.service()
        def generate(*args):
            raise ValueError('unavailable')
            yield
        with patch.object(local_tts,'stream_synthesize',generate):
            self.assertFalse(s._stream_reply('dev','req',['hello'],'calm',time.monotonic()))
        self.assertEqual(s.client.frames,[])
    def test_http_frames_deliver_before_end(self):
        with patch('urllib.request.urlopen',return_value=Response(frame(b'12')+frame(b'3456')+frame(b''))):
            it=local_tts.stream_synthesize('你好')
            self.assertEqual(next(it),b'12')
            self.assertEqual(next(it),b'3456')
            with self.assertRaises(StopIteration): next(it)
    def test_missing_end_truncated_and_odd_rejected(self):
        for raw in (frame(b'12'),struct.pack('<I',8)+b'12',frame(b'x')+frame(b''),frame(b'')):
            with patch('urllib.request.urlopen',return_value=Response(raw)):
                with self.assertRaises(ValueError): list(local_tts.stream_synthesize('你好'))
    def test_frame_bound(self):
        with patch('urllib.request.urlopen',return_value=Response(struct.pack('<I',1440002))):
            with self.assertRaises(ValueError): list(local_tts.stream_synthesize('你好'))
    def test_tts2_packets(self):
        p=st.packet(123,8000,b'abcd')
        self.assertEqual(struct.unpack('<4sIIII',p[:20]),(b'TTS2',123,8000,0,zlib.crc32(b'abcd')))
        self.assertEqual(st.packet(123,8004,flags=1),struct.pack('<4sIIII',b'TTS2',123,8004,1,0))
        self.assertEqual(len(st.packet(123,8004,flags=2)),20)
        for kwargs in ({'data':b'x'},{'offset':1,'data':b'xx'},{'data':b'xx','flags':1}):
            with self.assertRaises(ValueError): st.packet(123,**kwargs)

if __name__=='__main__': unittest.main()

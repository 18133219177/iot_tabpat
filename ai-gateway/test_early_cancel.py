import json,threading,time,unittest,os
from unittest.mock import Mock,patch
import gateway,speech,local_tts,stream_transport
from realtime import ReplyFeed,SpeechCancelled

class Info:
    def wait_for_publish(self,timeout):pass
    def is_published(self):return True

class CancelTests(unittest.TestCase):
    def test_busy_before_audio_retries_but_partial_audio_never_replays(self):
        import urllib.error
        s=self.service();calls=[]
        def generate(*args):
            calls.append(1)
            if len(calls)==1: raise urllib.error.HTTPError('local',429,'busy',{},None)
            yield b'12'
        with patch.object(local_tts,'stream_synthesize',generate):
            self.assertEqual(list(s._local_stream('hello','calm','d','r')),[b'12'])
        self.assertEqual(len(calls),2)
        calls.clear()
        def partial(*args):
            calls.append(1);yield b'12'
            raise urllib.error.HTTPError('local',429,'busy',{},None)
        with patch.object(local_tts,'stream_synthesize',partial):
            with self.assertRaises(urllib.error.HTTPError):list(s._local_stream('hello','calm','d','r'))
        self.assertEqual(len(calls),1)

    def test_superseded_nonstream_request_cannot_speak_later(self):
        import queue
        gw=object.__new__(gateway.AiGateway);gw.lock=threading.Lock();gw.seen_requests={}
        gw.states={};gw.voice_styles={};gw.speech=self.service();gw.speech.queue=queue.Queue(4);gw._publish_res=Mock()
        entered=threading.Event();release=threading.Event()
        def llm(dev,text):
            if text=='old':entered.set();release.wait(2)
            return text,[]
        gw._run_llm_turn=llm
        with patch.object(gateway,'AI_API_KEY','test'),patch.dict(os.environ,{'TTS_PROVIDER':'windows'}):
            t=threading.Thread(target=gw._handle_ai_request,args=('d',json.dumps({'req_id':'old','text':'old'})))
            t.start();self.assertTrue(entered.wait(2))
            gw._handle_ai_request('d',json.dumps({'req_id':'new','text':'new'}));release.set();t.join(2)
        with self.assertRaises(SpeechCancelled):gw.speech._check_cancelled('d','old')
        gw.speech._check_cancelled('d','new')

    def test_invalid_tool_arguments_never_execute_defaults(self):
        for args in ('{"on":','{}','[]'):
            gw=object.__new__(gateway.AiGateway);gw.history={};gw._build_env_summary=Mock(return_value='')
            gw._execute_tool=Mock()
            gw._call_llm=Mock(return_value={'choices':[{'message':{'tool_calls':[{'id':'t','function':{'name':'set_power','arguments':args}}]}}]})
            with self.assertRaises(ValueError):gw._run_llm_turn('d','test',lambda _:None)
            gw._execute_tool.assert_not_called()

    def service(self):
        s=object.__new__(speech.SpeechService)
        s.lock=threading.RLock();s.active=None;s.jobs={};s.cancelled_requests={};s.report=Mock()
        s.client=Mock();s.client.publish.return_value=Info()
        return s

    def test_cancel_during_synthesis_no_late_audio(self):
        s=self.service();feed=ReplyFeed();s.jobs[('d','r')]=feed
        entered=threading.Event();release=threading.Event();errors=[]
        def pcm(*args):
            entered.set();release.wait(2);yield b'12'*100
        def run():
            try:s._stream_reply('d','r',['hello'],'gentle',time.monotonic())
            except SpeechCancelled:errors.append('cancelled')
        with patch.object(local_tts,'stream_synthesize',pcm):
            t=threading.Thread(target=run);t.start();self.assertTrue(entered.wait(2))
            s.cancel('d','r');release.set();t.join(2)
        self.assertFalse(t.is_alive());self.assertEqual(errors,['cancelled'])
        frames=[c.args[1] for c in s.client.publish.call_args_list]
        self.assertEqual(len(frames),1)
        self.assertEqual(int.from_bytes(frames[0][12:16],'little'),2)

    def test_cancel_waiting_for_next_sentence(self):
        s=self.service();feed=ReplyFeed();s.jobs[('d','r')]=feed
        finished=threading.Event()
        def run():
            try:s._stream_reply('d','r',feed,'calm',time.monotonic())
            except SpeechCancelled:finished.set()
        t=threading.Thread(target=run);t.start();s.cancel('d','r')
        self.assertTrue(finished.wait(1));t.join(1)

    def test_stop_before_registration_is_remembered(self):
        import queue
        s=self.service();s.queue=queue.Queue(4)
        s.cancel('d','r');s.submit('d','r','late','calm')
        with self.assertRaises(SpeechCancelled):s._check_cancelled('d','r')

    def test_first_sentence_queued_before_llm_finishes_no_duplicate_submit(self):
        gw=object.__new__(gateway.AiGateway);gw.lock=threading.Lock();gw.seen_requests={}
        gw.states={'d':{'tts_stream':True}};gw.voice_styles={};gw.speech=Mock();gw._publish_res=Mock()
        def llm(dev,text,on_text):
            on_text('[tone:happy]First!')
            feed=gw.speech.submit.call_args.args[2]
            self.assertEqual(feed.pending.get_nowait(),'First!')
            self.assertFalse(feed.finished.is_set())
            on_text('Second!')
            return '[tone:happy]First!Second!',[]
        gw._run_llm_turn=llm
        with patch.object(gateway,'AI_API_KEY','test'),patch.dict(os.environ,{'TTS_PROVIDER':'cosyvoice'}):
            gw._handle_ai_request('d',json.dumps({'req_id':'r','text':'hello','speech_tone':'gentle'}))
        gw.speech.submit.assert_called_once()
        self.assertEqual(gw.speech.submit.call_args.args[3],'gentle')
        self.assertTrue(gw.speech.submit.call_args.args[2].finished.is_set())

if __name__=='__main__':unittest.main()

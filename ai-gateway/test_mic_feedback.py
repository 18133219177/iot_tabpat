import json,struct,unittest,urllib.error,zlib
from unittest.mock import Mock,patch
import local_asr as a

PCM=struct.pack('<h',1000)*8000

class MicFeedbackTests(unittest.TestCase):
    def receiver(self):
        with patch('threading.Thread.start'):
            r=a.MicReceiver(Mock(),Mock(),Mock())
        self.addCleanup(r.closed.set)
        return r

    def statuses(self,r):return [call.args[1] for call in r.on_status.call_args_list]

    def test_silence_never_calls_asr(self):
        r=self.receiver();r.processing.add('d')
        with patch.object(a,'transcribe') as transcribe:r._process('d',1,bytes(16000))
        transcribe.assert_not_called();r.on_utterance.assert_not_called()
        self.assertEqual(self.statuses(r)[-1]['status'],'empty');self.assertNotIn('d',r.processing)

    def test_busy_retries_then_delivers_once(self):
        r=self.receiver()
        busy=urllib.error.HTTPError('local',429,'busy',{},None)
        with patch.object(a,'transcribe',side_effect=[busy,('hello',100)]) as transcribe,patch.object(r.closed,'wait',return_value=False):
            r._process('d',1,PCM)
        self.assertEqual(transcribe.call_count,2);r.on_utterance.assert_called_once_with('d',1,'hello')
        self.assertEqual([x['status'] for x in self.statuses(r)],['transcribing','waiting','done'])
        self.assertFalse(r.failed)

    def test_failure_retained_then_expires(self):
        r=self.receiver()
        with patch.object(a,'transcribe',side_effect=TimeoutError),patch.object(a.time,'monotonic',return_value=10):r._process('d',1,PCM)
        self.assertTrue(self.statuses(r)[-1]['retryable'])
        with patch.object(a.time,'monotonic',return_value=71):r._expire()
        self.assertFalse(r.failed);self.assertFalse(self.statuses(r)[-1]['retryable'])

    def test_duplicate_retry_starts_only_one_worker(self):
        r=self.receiver();r.failed[('d',1)]={'pcm':PCM,'expires':float('inf')}
        with patch('threading.Thread') as thread:
            r.retry('d',1,'request');r.retry('d',1,'request')
        self.assertEqual(thread.call_count,1);self.assertNotIn(('d',1),r.failed)

    def test_busy_retry_preserves_cache_and_reports(self):
        r=self.receiver();entry={'pcm':PCM,'expires':float('inf')};r.failed[('d',1)]=entry
        r.processing.update(['a','b','c','e'])
        with patch('threading.Thread') as thread:r.retry('d',1,'retry')
        thread.assert_not_called();self.assertIs(r.failed[('d',1)],entry)
        self.assertTrue(self.statuses(r)[-1]['retryable'])

    def test_successful_retry_consumes_cache_once(self):
        r=self.receiver();r.failed[('d',1)]={'pcm':PCM,'expires':float('inf')}
        with patch('threading.Thread') as thread:r.retry('d',1,'retry')
        args=thread.call_args.kwargs['args']
        with patch.object(a,'transcribe',return_value=('hello',10)):r._process(*args)
        self.assertFalse(r.failed);r.on_utterance.assert_called_once_with('d',1,'hello')
        r.retry('d',1,'retry-again')
        r.on_utterance.assert_called_once()
        self.assertFalse(self.statuses(r)[-1]['retryable'])

    def test_cache_is_bounded(self):
        r=self.receiver()
        with patch.object(a,'transcribe',side_effect=TimeoutError):
            for i in range(6):r._process('d',i,PCM)
        self.assertEqual(len(r.failed),4)

    def test_upload_timeout_has_feedback(self):
        r=self.receiver();crc=zlib.crc32(PCM)
        with patch.object(a.time,'monotonic',return_value=0):r.on_packet('d',struct.pack('<4sIIII',b'MIC1',1,0,len(PCM),crc)+PCM[:8000])
        self.assertEqual(self.statuses(r)[-1]['status'],'receiving')
        with patch.object(a.time,'monotonic',return_value=16):r._expire()
        self.assertFalse(r.active);self.assertEqual(self.statuses(r)[-1]['status'],'error')

if __name__=='__main__':unittest.main()

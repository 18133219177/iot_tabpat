import io,json,unittest
from realtime import read_completion,Sentences,ReplyFeed,SpeechCancelled

def event(delta, finish=None):
    return ('data: '+json.dumps({'choices':[{'delta':delta,'finish_reason':finish}]})+'\n\n').encode()

class RealtimeTests(unittest.TestCase):
    def test_first_sentence_starts_immediately_tail_coalesces(self):
        f=ReplyFeed();f.put('First.');it=iter(f)
        self.assertEqual(next(it),'First.')
        f.put('Second.');f.put('Third.');f.finish()
        self.assertEqual(list(it),['Second.Third.'])

    def test_coalescing_preserves_order_and_limit(self):
        f=ReplyFeed()
        for text in ('first','a'*70,'b'*40,'c'*60,'last'):f.put(text)
        f.finish()
        self.assertEqual(list(f),['first','a'*70,'b'*40+'c'*60,'last'])

    def test_cancel_discards_carried_tail(self):
        f=ReplyFeed()
        for text in ('first','a'*70,'b'*40):f.put(text)
        it=iter(f);self.assertEqual(next(it),'first');self.assertEqual(next(it),'a'*70)
        f.cancelled.set()
        with self.assertRaises(SpeechCancelled):next(it)

    def test_long_sentence_waits_for_boundary_and_english_period(self):
        out=[];s=Sentences(out.append);s.push('字'*110);self.assertEqual(out,[])
        s.push('。');self.assertEqual(''.join(out),'字'*110+'。')
        out=[];s=Sentences(out.append);s.push('Hello. Next');self.assertEqual(out,['Hello.'])
    def test_sentences_and_split_tone(self):
        out=[];s=Sentences(out.append)
        s.push('[to');s.push('ne:calm]第一句。下一');self.assertEqual(out,['第一句。'])
        s.push('句！');s.push('',True);self.assertEqual(out,['第一句。','下一句！'])
    def test_stream_emits_before_done(self):
        out=[]
        def lines():
            yield event({'content':'第一句。'})
            self.assertEqual(out,['第一句。'])
            yield event({'content':'第二句。'},'stop')
            yield b'data: [DONE]\n'
        result=read_completion(lines(),out.append)
        self.assertEqual(result['choices'][0]['message']['content'],'第一句。第二句。')
    def test_tools_fragmented(self):
        raw=event({'tool_calls':[{'index':0,'id':'x','function':{'name':'light','arguments':'{"on":'}}]})
        raw+=event({'tool_calls':[{'index':0,'function':{'arguments':'true}'}}]},'tool_calls')+b'data: [DONE]\n'
        msg=read_completion(io.BytesIO(raw))['choices'][0]['message']
        self.assertEqual(json.loads(msg['tool_calls'][0]['function']['arguments']),{'on':True})
    def test_truncation_not_success(self):
        with self.assertRaises(ValueError):read_completion(io.BytesIO(event({'content':'partial'})))
    def test_cancel_discards_queue_and_late_content(self):
        f=ReplyFeed();f.put('first');f.cancelled.set();f.put('late');f.finish()
        with self.assertRaises(SpeechCancelled):list(f)
    def test_feed_end_and_error(self):
        f=ReplyFeed();f.put('first');f.finish();self.assertEqual(list(f),['first'])
        f=ReplyFeed();f.finish('broken')
        with self.assertRaises(RuntimeError):list(f)

if __name__=='__main__':unittest.main()

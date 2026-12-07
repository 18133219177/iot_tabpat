import sys, unittest
sys.path.insert(0,'D:/iot-lab/ai-gateway')
from realtime import Sentences

FIRST='现在室内实测温度是三十一度，湿度百分之六十，'
TAIL='稍微有些闷热，可以适当通风。'
class FirstClauseTests(unittest.TestCase):
    def test_long_first_clause_starts_before_sentence_end(self):
        out=[];s=Sentences(out.append)
        for ch in FIRST:s.push(ch)
        self.assertEqual(out,[FIRST])
        for ch in TAIL:s.push(ch)
        self.assertEqual(out,[FIRST,TAIL])

    def test_short_greeting_waits_and_only_first_clause_is_early(self):
        out=[];s=Sentences(out.append);s.push('你好，')
        self.assertEqual(out,[])
        s.push('今天也很高兴陪着你。');self.assertEqual(out,['你好，今天也很高兴陪着你。'])
        s.push(FIRST);self.assertEqual(len(out),1)
        s.push(TAIL);self.assertEqual(out[1],FIRST+TAIL)

    def test_complete_sentence_in_one_chunk_is_not_split(self):
        out=[];Sentences(out.append).push(FIRST+TAIL)
        self.assertEqual(out,[FIRST+TAIL])

    def test_ascii_number_separator_never_triggers_early_speech(self):
        out=[];s=Sentences(out.append);s.push('今天的设备累计处理数据量是 12,345')
        self.assertEqual(out,[])
        s.push(' 字节。');self.assertEqual(out,['今天的设备累计处理数据量是 12,345 字节。'])

    def test_partial_tone_tag_does_not_count_toward_minimum(self):
        out=[];s=Sentences(out.append);s.push('[tone:');s.push('gentle]你好，')
        self.assertEqual(out,[])
        for ch in FIRST:s.push(ch)
        self.assertTrue(out)
        self.assertEqual(''.join(out)+s.buffer,'你好，'+FIRST)
        self.assertNotIn('[tone:', ''.join(out))

    def test_final_partial_reply_preserves_text(self):
        out=[];s=Sentences(out.append)
        for ch in FIRST:s.push(ch)
        s.push('剩余文字',True)
        self.assertEqual(''.join(out),FIRST+'剩余文字')
        self.assertEqual(len(out),2)

if __name__=='__main__':unittest.main()

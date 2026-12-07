import sys,tempfile,unittest,json,threading
from pathlib import Path
from unittest.mock import Mock
sys.path.insert(0,'D:/iot-lab/ai-gateway')
import gateway
from memory_store import MemoryStore

class MemoryGatewayTests(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory();self.addCleanup(tmp.cleanup)
        self.gw=object.__new__(gateway.AiGateway);g=self.gw
        g.long_memory=MemoryStore(Path(tmp.name)/'memory.sqlite3')
        g.history={};g.lock=threading.Lock();g.seen_requests={};g.states={};g.voice_styles={}
        g.speech=Mock();g.client=Mock();g._publish_res=Mock();g._build_env_summary=Mock(return_value='')
        g._call_llm=Mock(return_value={'choices':[{'message':{'content':'answer'}}]})
    def test_explicit_chat_save_does_not_call_model(self):
        self.gw._run_llm_turn=Mock()
        self.gw._handle_ai_request('a',json.dumps({'req_id':'r','text':'记住：我的暗号是松果','context':[]}))
        self.gw._run_llm_turn.assert_not_called()
        self.assertEqual(self.gw.long_memory.list('a')[0]['text'],'我的暗号是松果')
        self.assertTrue(any(c.args[2]=='done' for c in self.gw._publish_res.call_args_list))
    def test_new_context_uses_persisted_facts_only_for_same_device(self):
        self.gw.long_memory.mutate('a','save','save',text='我的暗号是松果')
        self.gw.long_memory=MemoryStore(self.gw.long_memory.path)
        self.gw._call_llm=Mock(return_value={'choices':[{'message':{'content':'answer'}}]})
        self.gw._run_llm_turn('a','暗号是什么',context=[])
        self.assertIn('松果',self.gw._call_llm.call_args.args[0][0]['content'])
        self.gw._run_llm_turn('b','暗号是什么',context=[])
        self.assertNotIn('松果',self.gw._call_llm.call_args.args[0][0]['content'])
    def test_management_ack_lists_only_target_device(self):
        self.gw._handle_ai_request('a',json.dumps({'req_id':'save','action':'memory_save','text':'偏好蓝色'}))
        body=json.loads(self.gw.client.publish.call_args.args[1])
        self.assertTrue(body['ok']);self.assertEqual(len(body['memories']),1)
        self.gw._handle_ai_request('b',json.dumps({'req_id':'list','action':'memory_list'}))
        self.assertEqual(json.loads(self.gw.client.publish.call_args.args[1])['memories'],[])

if __name__=='__main__':unittest.main()

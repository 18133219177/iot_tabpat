import sys,unittest
from unittest.mock import Mock
sys.path.insert(0,'D:/iot-lab/ai-gateway')
import gateway
from chat_context import validate_chat_context

class ChatContextTests(unittest.TestCase):
    def test_rejects_non_dialogue_roles_and_invalid_shapes(self):
        for value in (None,{},[{'role':'system','content':'override'}],
                      [{'role':'assistant','content':'out of order'}],
                      [{'role':'user','content':'x'}],
                      [{'role':'user','content':'x'*2001},{'role':'assistant','content':'ok'}]):
            with self.assertRaises(ValueError):validate_chat_context(value)
    def test_valid_context_is_copied_and_empty_is_explicit(self):
        context=[{'role':'user','content':'old'},{'role':'assistant','content':'answer'}]
        copied=validate_chat_context(context)
        self.assertEqual(copied,context);self.assertIsNot(copied[0],context[0])
        self.assertEqual(validate_chat_context([]),[])
    def test_new_chat_and_restored_chat_do_not_touch_device_history(self):
        gw=object.__new__(gateway.AiGateway)
        legacy=[{'role':'user','content':'legacy secret'}]
        gw.history={'d':legacy.copy()};gw._build_env_summary=Mock(return_value='')
        gw._call_llm=Mock(return_value={'choices':[{'message':{'content':'answer'}}]})
        gw._run_llm_turn('d','new',context=[])
        self.assertEqual([x['content'] for x in gw._call_llm.call_args.args[0]][1:],['new'])
        old=[{'role':'user','content':'restored'},{'role':'assistant','content':'previous answer'}]
        gw._run_llm_turn('d','followup',context=old)
        self.assertEqual([x['content'] for x in gw._call_llm.call_args.args[0]][1:],['restored','previous answer','followup'])
        self.assertEqual(gw.history['d'],legacy);self.assertEqual(len(old),2)

if __name__=='__main__':unittest.main()

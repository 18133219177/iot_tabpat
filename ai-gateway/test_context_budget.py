import unittest
from context_budget import assemble,estimate
class BudgetTests(unittest.TestCase):
    def test_pairs_and_current_question_preserved(self):
        history=[{"role":r,"content":"长"*100} for r in ["user","assistant"]*10]
        messages,stats=assemble("rules","当前问题",history,[],[],limit=1000)
        self.assertEqual("当前问题",messages[-1]["content"])
        self.assertEqual(0,stats["history_messages"]%2)
        self.assertLessEqual(stats["estimated_input_tokens"],1000)
    def test_long_current_input_is_not_silently_truncated(self):
        query="字"*5000
        messages,stats=assemble("rules",query,[],[],[],limit=100)
        self.assertEqual(query,messages[-1]["content"])
        self.assertTrue(stats["base_over_budget"])
    def test_tools_and_memory_are_counted(self):
        messages,stats=assemble("rules","hi",[],[{"id":1,"text":"字"*1000}],[{"description":"x"*100}],limit=300)
        self.assertEqual(0,stats["memory_items"])
        self.assertEqual(estimate(messages)+estimate([{"description":"x"*100}]),stats["estimated_input_tokens"])

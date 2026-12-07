import unittest,tempfile
from pathlib import Path
from memory_store import MemoryStore
class RelevanceTests(unittest.TestCase):
    def test_irrelevant_facts_are_not_sent(self):
        with tempfile.TemporaryDirectory() as folder:
            store=MemoryStore(Path(folder)/"memory.sqlite3")
            store.mutate("a","1","save",text="我喜欢蓝色")
            store.mutate("a","2","save",text="我的项目是温室浇水")
            self.assertEqual([],store.relevant("a","现在温度多少"))
            self.assertEqual(1,len(store.relevant("a","温室项目进展")))
            self.assertEqual([],store.relevant("b","温室项目进展"))

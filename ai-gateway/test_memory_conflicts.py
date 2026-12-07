import sys,unittest,tempfile
from pathlib import Path
sys.path.insert(0,'D:/iot-lab/ai-gateway')
from memory_store import MemoryStore,MemoryConflict,memory_category

class ConflictTests(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory();self.addCleanup(tmp.cleanup)
        self.store=MemoryStore(Path(tmp.name)/'m.sqlite3')
    def test_conservative_categories(self):
        for value in ('我喜欢蓝色','我现在更喜欢绿色','现在更喜欢绿色','我最喜欢的颜色是紫色'):
            self.assertEqual('color',memory_category(value))
        self.assertEqual('name',memory_category('我的名字是小林'))
        for value in ('我喜欢茶','我喜欢咖啡','妈妈喜欢蓝色','我不喜欢蓝色','我喜欢蓝色的杯子','我的项目是温室','我叫妈妈吃饭','我叫他小王','请叫我起床'):
            self.assertIsNone(memory_category(value))
    def test_conflict_does_not_write_and_explicit_update_replaces(self):
        old=self.store.mutate('a','1','save',text='我喜欢蓝色')
        with self.assertRaises(MemoryConflict) as caught:
            self.store.mutate('a','2','save',text='我现在更喜欢绿色')
        self.assertEqual(old['id'],caught.exception.items[0]['id'])
        self.assertEqual(1,len(self.store.list('a')))
        self.store.chat('a','3',f"更新记忆编号 {old['id']}：我现在更喜欢绿色")
        self.assertEqual('我现在更喜欢绿色',self.store.list('a')[0]['text'])
        self.assertEqual(2,self.store.list('a')[0]['revision'])
        self.store.chat('a','3',f"更新记忆编号 {old['id']}：我现在更喜欢绿色")
        self.assertEqual(2,self.store.list('a')[0]['revision'])
    def test_voice_conflict_gives_instruction_without_false_success(self):
        self.store.chat('a','1','记住：我喜欢蓝色')
        reply=self.store.chat('a','2','记住：我喜欢绿色')
        self.assertIn('更新记忆编号',reply)
        self.assertEqual('我喜欢蓝色',self.store.list('a')[0]['text'])
    def test_other_device_and_other_preferences_unaffected(self):
        self.store.mutate('a','1','save',text='我喜欢蓝色')
        self.store.mutate('b','2','save',text='我喜欢绿色')
        self.store.mutate('a','3','save',text='我喜欢茶')
        self.store.mutate('a','4','save',text='我喜欢咖啡')
        self.assertEqual(3,len(self.store.list('a')))

if __name__=='__main__':unittest.main()

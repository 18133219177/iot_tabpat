import sys,tempfile,unittest,sqlite3
from contextlib import closing
from pathlib import Path
sys.path.insert(0,'D:/iot-lab/ai-gateway')
from memory_store import MemoryStore, parse_memory_command

class MemoryStoreTests(unittest.TestCase):
    def test_receipts_do_not_keep_deleted_fact_text(self):
        fact='PRIVATE_FACT_42'
        item=self.store.mutate('a','1','save',text=fact)
        self.store.mutate('a','2','delete',memory_id=item['id'],revision=1)
        with closing(sqlite3.connect(self.path)) as db:
            self.assertNotIn(fact,str(db.execute('SELECT * FROM memory_operations').fetchall()))
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.addCleanup(self.tmp.cleanup)
        self.path=Path(self.tmp.name)/'memory.sqlite3';self.store=MemoryStore(self.path)
    def test_persists_reopen_and_device_isolation(self):
        self.store.mutate('a','r','save',text='我喜欢柔和的灯光')
        self.assertEqual(MemoryStore(self.path).list('a')[0]['text'],'我喜欢柔和的灯光')
        self.assertEqual(self.store.list('b'),[])
    def test_duplicate_request_does_not_restore_deleted_memory(self):
        item=self.store.mutate('a','save-1','save',text='我叫小林')
        self.store.mutate('a','del-1','delete',memory_id=item['id'],revision=1)
        self.store.mutate('a','save-1','save',text='我叫小林')
        self.assertEqual(self.store.list('a'),[])
        with self.assertRaises(ValueError):self.store.mutate('a','save-1','save',text='different')
    def test_edit_conflict_and_cross_device_delete_are_rejected(self):
        item=self.store.mutate('a','1','save',text='我喜欢蓝色')
        self.store.mutate('a','2','update',text='我喜欢绿色',memory_id=item['id'],revision=1)
        with self.assertRaises(ValueError):self.store.mutate('a','3','update',text='旧内容',memory_id=item['id'],revision=1)
        with self.assertRaises(ValueError):self.store.mutate('b','4','delete',memory_id=item['id'],revision=2)
        self.assertEqual(self.store.list('a')[0]['text'],'我喜欢绿色')
    def test_clear_is_scoped_and_exact_duplicates_are_collapsed(self):
        self.store.mutate('a','1','save',text='偏好一');self.store.mutate('a','2','save',text='偏好一')
        self.store.mutate('b','3','save',text='偏好二');self.assertEqual(len(self.store.list('a')),1)
        self.store.mutate('a','4','clear');self.assertEqual(self.store.list('a'),[]);self.assertEqual(len(self.store.list('b')),1)
    def test_retrieval_prefers_matching_fact_and_is_bounded(self):
        self.store.mutate('a','1','save',text='我的项目是温室自动浇水')
        for i in range(10):self.store.mutate('a',str(i+2),'save',text=f'其他资料{i}')
        found=self.store.relevant('a','温室浇水项目做到哪了')
        self.assertIn('温室',found[0]['text']);self.assertLessEqual(len(found),8)
    def test_bounds_and_plain_chat_never_becomes_memory(self):
        for value in ('','x'*301):
            with self.assertRaises(ValueError):self.store.mutate('a','x','save',text=value)
        for text in ('我喜欢蓝色','不要记住我的名字','你能记住事情吗','如果我说记住这件事会怎样'):
            self.assertIsNone(parse_memory_command(text))
        self.assertEqual(parse_memory_command('请记住：我喜欢蓝色'),('save','我喜欢蓝色'))
        self.assertEqual(parse_memory_command('你记得我什么？'),('list',''))
        self.assertEqual(parse_memory_command('忘掉这件事'),('ambiguous',''))

if __name__=='__main__':unittest.main()

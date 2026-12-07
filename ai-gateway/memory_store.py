"""Explicit, device-scoped long-term facts. No automatic extraction or model writes."""
from contextlib import contextmanager
import json
import hashlib
from pathlib import Path
import re
import sqlite3
import time


def memory_category(text):
    value=text.strip().rstrip('。！! ')
    if re.fullmatch(r'(?:我)?(?:现在)?(?:更|最)?喜欢(?:的颜色是)?(?:红|橙|黄|绿|青|蓝|紫|粉|黑|白|灰|棕|金|银)色',value):
        return 'color'
    if re.fullmatch(r'(?:我的名字是|我的称呼是)[\u4e00-\u9fffA-Za-z0-9· ]{1,20}',value):
        return 'name'
    return None


class MemoryConflict(ValueError):
    def __init__(self,items):
        self.items=items
        super().__init__('已有同类记忆，尚未保存。请选择要更新的旧记忆并确认。')


def parse_memory_command(text):
    text=text.strip()
    plain=text.rstrip('。！？?! ')
    if plain in ('你记得我什么','你记住了什么','你都记住了什么','查看记忆','查看长期记忆','我的记忆'):
        return 'list',''
    if plain in ('记住','记住这件事','请记住这件事','忘掉这件事','忘记这件事','忘掉它','忘记它','清除所有记忆','清空记忆','忘记所有记忆'):
        return 'ambiguous',''
    if text.endswith(('?','？')):
        return None
    match=re.fullmatch(r'(?:请)?更新记忆编号\s*(\d+)\s*[：:]\s*(.+)',text)
    if match:
        return 'update_id',(int(match.group(1)),match.group(2).strip())
    match=re.fullmatch(r'(?:请)?(?:帮我)?记住(?:这件事)?[：:,，\s]*(.+)',text)
    if match:
        content=match.group(1).strip()
        if content.startswith(('是什么意思','什么','了吗','了什么','吗')):return None
        return 'save',content
    match=re.fullmatch(r'(?:请)?(?:忘记|忘掉|删除记忆)[：:,，\s]*(.+)',plain)
    if match:
        content=match.group(1).strip()
        number=re.fullmatch(r'(?:编号|第)\s*(\d+)\s*(?:条)?',content)
        return ('delete_id',number.group(1)) if number else ('delete_text',content)
    return None


class MemoryStore:
    def __init__(self,path):
        self.path=Path(path)
        with self._db(write=True) as db:
            db.execute('''CREATE TABLE IF NOT EXISTS memories (
                id INTEGER PRIMARY KEY AUTOINCREMENT, device TEXT NOT NULL,
                text TEXT NOT NULL, revision INTEGER NOT NULL DEFAULT 1,
                updated_at INTEGER NOT NULL, UNIQUE(device,text))''')
            db.execute('''CREATE TABLE IF NOT EXISTS memory_operations (
                device TEXT NOT NULL, request_id TEXT NOT NULL,
                fingerprint TEXT NOT NULL, result TEXT NOT NULL,
                PRIMARY KEY(device,request_id))''')

    @contextmanager
    def _db(self,write=False):
        db=sqlite3.connect(str(self.path),timeout=5)
        db.row_factory=sqlite3.Row
        try:
            if write:db.execute('BEGIN IMMEDIATE')
            yield db
            db.commit()
        except Exception:
            db.rollback()
            raise
        finally:db.close()

    def list(self,device):
        with self._db() as db:
            return [dict(row) for row in db.execute(
                'SELECT id,text,revision,updated_at FROM memories WHERE device=? ORDER BY updated_at DESC,id DESC',(device,))]

    def mutate(self,device,request_id,action,text='',memory_id=None,revision=None,*,resolve_revision=False):
        if not isinstance(device,str) or not device or len(device)>128 or not isinstance(request_id,str) or not request_id or len(request_id)>128:
            raise ValueError('记忆请求标识无效')
        if action not in ('save','update','delete','clear'):raise ValueError('未知记忆操作')
        if not isinstance(text,str):raise ValueError('记忆内容无效')
        text=text.strip()
        if action in ('save','update') and not 1<=len(text)<=300:raise ValueError('每条记忆需为 1 到 300 字')
        if action in ('update','delete') and (type(memory_id) is not int or memory_id<=0 or
            (not (resolve_revision and revision is None) and (type(revision) is not int or revision<=0))):
            raise ValueError('请刷新记忆列表后重试')
        fingerprint=hashlib.sha256(json.dumps([action,text,memory_id,revision],ensure_ascii=False).encode('utf-8')).hexdigest()
        with self._db(write=True) as db:
            prior=db.execute('SELECT fingerprint,result FROM memory_operations WHERE device=? AND request_id=?',(device,request_id)).fetchone()
            if prior:
                if prior['fingerprint']!=fingerprint:raise ValueError('重复请求内容不一致')
                return json.loads(prior['result'])
            if resolve_revision and revision is None:
                current=db.execute('SELECT revision FROM memories WHERE device=? AND id=?',(device,memory_id)).fetchone()
                if current is None:raise ValueError('没有找到这个记忆编号，请在 App 查看后重试')
                revision=current['revision']
            now=int(time.time()*1000)
            try:
                if action=='save':
                    existing=db.execute('SELECT id,revision FROM memories WHERE device=? AND text=?',(device,text)).fetchone()
                    if existing:
                        result=dict(id=existing['id'],revision=existing['revision'],detail='这条内容已经记住了。')
                    else:
                        category=memory_category(text)
                        if category:
                            candidates=[dict(row) for row in db.execute('SELECT id,text,revision,updated_at FROM memories WHERE device=?',(device,))
                                        if memory_category(row['text'])==category]
                            if candidates:raise MemoryConflict(candidates)
                        count=db.execute('SELECT count(*) FROM memories WHERE device=?',(device,)).fetchone()[0]
                        if count>=100:raise ValueError('已保存 100 条记忆，请先整理或删除部分内容')
                        cursor=db.execute('INSERT INTO memories(device,text,updated_at) VALUES(?,?,?)',(device,text,now))
                        result=dict(id=cursor.lastrowid,revision=1,detail='已保存长期记忆。')
                elif action=='update':
                    cursor=db.execute('UPDATE memories SET text=?,revision=revision+1,updated_at=? WHERE device=? AND id=? AND revision=?',
                                      (text,now,device,memory_id,revision))
                    if cursor.rowcount!=1:raise ValueError('这条记忆已变更或删除，请刷新后重试')
                    result=dict(id=memory_id,revision=revision+1,detail='已更新长期记忆。')
                elif action=='delete':
                    cursor=db.execute('DELETE FROM memories WHERE device=? AND id=? AND revision=?',(device,memory_id,revision))
                    if cursor.rowcount!=1:raise ValueError('这条记忆已变更或删除，请刷新后重试')
                    result=dict(id=memory_id,detail='已删除长期记忆，聊天记录仍保留。')
                else:
                    db.execute('DELETE FROM memories WHERE device=?',(device,))
                    result=dict(detail='已清空长期记忆，聊天记录仍保留。')
            except sqlite3.IntegrityError as exc:
                raise ValueError('已有相同内容的记忆，请刷新后查看') from exc
            db.execute('INSERT INTO memory_operations(device,request_id,fingerprint,result) VALUES(?,?,?,?)',
                       (device,request_id,fingerprint,json.dumps(result,ensure_ascii=False)))
            return result

    def relevant(self,device,query):
        def terms(value):
            words=set(re.findall(r'[a-z0-9]+',value.lower()))
            for segment in re.findall(r'[\u4e00-\u9fff]+',value):
                words.update(segment[i:i+2] for i in range(len(segment)-1))
            return words
        query_terms=terms(query)
        def score(item):
            overlap=len(terms(item['text']) & query_terms)
            profile=any(word in item['text'] for word in ('我叫','名字','称呼','喜欢','偏好','习惯','项目','职业'))
            return overlap,profile,item['updated_at'],item['id']
        return sorted((item for item in self.list(device) if score(item)[0] > 0),key=score,reverse=True)[:8]

    def chat(self,device,request_id,text):
        command=parse_memory_command(text)
        if command is None:return None
        action,content=command
        if action=='ambiguous':return '请说“记住：具体内容”或“忘记编号 1”。也可以在 App 的长期记忆中选择、修改或清空。'
        if action=='save':
            try:result=self.mutate(device,request_id,'save',text=content)
            except MemoryConflict as exc:
                item=exc.items[0]
                return f"已有同类记忆，编号 {item['id']}：{item['text']}。这次尚未保存。要替换它，请说：更新记忆编号 {item['id']}：加上新内容。也可以到 App 选择编辑。"
            return result['detail']+' '+content[:50]+('…' if len(content)>50 else '')
        items=self.list(device)
        if action=='update_id':
            memory_id,new_text=content
            return self.mutate(device,request_id,'update',text=new_text,memory_id=memory_id,resolve_revision=True)['detail']
        if action=='list':
            if not items:return '我还没有保存你的长期记忆。你可以说“记住：我喜欢的颜色是蓝色”。'
            examples='；'.join(f"编号{x['id']}：{x['text'][:25]}" for x in items[:3])
            return f'我保存了 {len(items)} 条长期记忆，比如：{examples}。完整内容可在 App 的长期记忆中查看。'
        matches=[item for item in items if (str(item['id'])==content if action=='delete_id' else item['text'].rstrip('。 ')==content.rstrip('。 '))]
        if len(matches)!=1:return '没有找到唯一对应的记忆，请在 App 长期记忆中选择，或说“忘记编号”加上编号。'
        item=matches[0]
        return self.mutate(device,request_id,'delete',memory_id=item['id'],revision=item['revision'])['detail']

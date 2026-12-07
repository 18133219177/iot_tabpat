import re
from datetime import datetime

def _number(n):
    digits = '零一二三四五六七八九'
    if n < 10:
        return digits[n]
    tens, units = divmod(n, 10)
    return (digits[tens] if tens > 1 else '') + '十' + (digits[units] if units else '')

def clock_reply(text, now=None):
    if not re.fullmatch(r'(?:请问[，, ]*)?(?:现在几点(?:了|钟)?|几点了|现在是什么时间|现在的时间是几点)[？?。！!]*', text.strip()):
        return None
    now = now or datetime.now()
    minute = ('零' if 0 < now.minute < 10 else '') + _number(now.minute) + '分' if now.minute else '整'
    return '现在是' + _number(now.hour) + '点' + minute + '。'

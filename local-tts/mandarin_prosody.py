import re
digits = '零一二三四五六七八九'
def spoken_number(value):
    integer, _, fraction = value.lstrip('-').partition('.')
    n = int(integer)
    parts = ''
    for power, unit in ((100,'百'),(10,'十'),(1,'')):
        digit, n = divmod(n,power)
        if digit:
            if not (power==10 and digit==1 and not parts):
                parts += digits[digit]
            parts += unit
        elif parts and n and not parts.endswith('零'):
            parts += '零'
    fraction = fraction.rstrip('0')
    return ('负' if value.startswith('-') else '') + (parts or '零') + ('点'+''.join(digits[int(x)] for x in fraction) if fraction else '')

def spoken_form(text):
    def measure(match):
        value, unit = match.groups()
        number = spoken_number(value)
        return '百分之'+number if unit=='%' else number+'摄氏度'
    text = re.sub(r'(?<![\d.])(-?\d{1,3}(?:\.\d+)?)\s*(°C|℃|%)',measure,text)
    return re.sub(r'[～~]+(?=[。！？!?]|$)', '', text)

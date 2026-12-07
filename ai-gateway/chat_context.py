"""Accept only bounded, complete user/assistant pairs from the local chat archive."""
def validate_chat_context(value):
    if not isinstance(value,list) or len(value)>20 or len(value)%2:
        raise ValueError('invalid conversation context')
    result=[]
    for index,item in enumerate(value):
        role='user' if index%2==0 else 'assistant'
        if not isinstance(item,dict) or item.get('role')!=role:
            raise ValueError('invalid conversation role')
        content=item.get('content')
        if not isinstance(content,str) or not content.strip() or len(content)>(2000 if role=='user' else 4000):
            raise ValueError('invalid conversation text')
        result.append({'role':role,'content':content})
    return result

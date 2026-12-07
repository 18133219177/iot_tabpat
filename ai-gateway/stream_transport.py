"""TTS2 bounded, per-frame CRC transport helpers."""
import struct
import zlib

CAPACITY = 128000
MAX_PCM = 1440000
CHUNK = 8000
STREAM_MAX_CHARS = 100


def enabled(mode, parts):
    if mode == '0':
        return False
    if mode == '1':
        return True
    # Only ultra-short acknowledgements (<= 12 chars) skip streaming.
    return sum(len(part) for part in parts) > 12


def stream_parts(text, max_chars=STREAM_MAX_CHARS):
    """Keep streaming utterances contiguous up to max_chars to avoid mid-reply prefill gaps."""
    text = text.strip()
    if not text:
        return []
    if len(text) <= max_chars:
        return [text]
    parts, start = [], 0
    while start < len(text):
        if len(text) - start <= max_chars:
            parts.append(text[start:].strip())
            break
        window = text[start:start + max_chars]
        cut = -1
        for sep in ('。', '！', '？', '!', '?', '；', ';', '\n', '，', ','):
            pos = window.rfind(sep)
            if pos >= max_chars // 3:
                cut = pos + 1
                break
        if cut <= 0:
            cut = max_chars
        chunk = text[start:start + cut].strip()
        if chunk:
            parts.append(chunk)
        start += cut
    return [p for p in parts if p]


def packet(transfer_id, offset=0, data=b'', flags=0):
    if flags not in (0, 1, 2) or offset < 0 or offset % 2 or offset > MAX_PCM:
        raise ValueError('invalid stream header')
    if (flags == 0 and (not data or len(data) % 2 or len(data) > CHUNK or offset + len(data) > MAX_PCM)) or (flags != 0 and data):
        raise ValueError('invalid stream payload')
    return struct.pack('<4sIIII', b'TTS2', transfer_id, offset, flags, zlib.crc32(data)) + data

"""Persistent GPU synthesis, private to this machine; no cloud credentials."""
import io
import json
import os
from pathlib import Path
import sys
import threading
import time
import struct
from mandarin_prosody import spoken_form
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = Path(__file__).resolve().parent
sys.path[:0] = [str(ROOT/'CosyVoice'), str(ROOT/'CosyVoice/third_party/Matcha-TTS')]
import numpy as np
import torch
import torchaudio
import soxr
import whisper
from cosyvoice.cli.cosyvoice import AutoModel

INSTRUCTIONS = {
    'calm': 'You are a helpful assistant.<|endofprompt|>',
    'happy': 'You are a helpful assistant. 请用轻快自然的普通话交谈，按句意停顿。<|endofprompt|>',
    'gentle': 'You are a helpful assistant. 请用自然的普通话轻松交谈，声音温和，语速适中，句尾自然收住。<|endofprompt|>',
}
ASR_MODEL_NAME = os.environ.get('ASR_MODEL', 'small').strip() or 'small'
ASR_PROMPT = '以下是普通话日常对话，可能包含温湿度、空气质量、灯光颜色、亮度、音量、赛博朋克、表情、时钟、休眠等桌面宠物控制指令。'
MAX_ASR_PCM = 16000 * 2 * 20  # 20 seconds @ 16 kHz PCM16 mono
tts_lock = threading.Lock()
asr_lock = threading.Lock()
model = None
asr_model = None

def transcribe_pcm16(raw_pcm):
    started = time.monotonic()
    audio = np.frombuffer(raw_pcm, dtype='<i2').astype(np.float32) / 32768.0
    with torch.inference_mode():
        result = asr_model.transcribe(
            audio,
            language='zh',
            fp16=True,
            initial_prompt=ASR_PROMPT,
            condition_on_previous_text=False,
            no_speech_threshold=0.65,
        )
    text = (result.get('text') or '').strip()
    asr_ms = round((time.monotonic() - started) * 1000)
    audio_ms = round(len(raw_pcm) / 32)
    print(json.dumps({'asr_text': text, 'asr_ms': asr_ms, 'audio_ms': audio_ms}, ensure_ascii=False), flush=True)
    return text, asr_ms, audio_ms


def synthesize_stream(text, tone, streaming=True):
    started = time.monotonic()
    total = 0
    # Upstream grows this field while streaming; reset it for every request.
    model.model.token_hop_len = 25
    model.model.stream_scale_factor = 1
    converter = soxr.ResampleStream(model.sample_rate,16000,1,dtype='float32')
    emitted=0
    with torch.inference_mode():
        for item in model.inference_instruct2(spoken_form(text), INSTRUCTIONS[tone],
                '', zero_shot_spk_id=tone, stream=streaming):
            if not total:
                print(json.dumps({'model_first_yield_ms':round((time.monotonic()-started)*1000)}),flush=True)
            speech = item['tts_speech'].detach().cpu()
            total += speech.shape[-1]
            if total > model.sample_rate * 45:
                raise ValueError('audio too long')
            signal=converter.resample_chunk(speech.reshape(-1).float().numpy(),last=False)
            pcm=(np.clip(signal,-1,1)*32767).astype('<i2').tobytes()
            if pcm:
                if not emitted: print(json.dumps({'tone':tone,'first_pcm_ms':round((time.monotonic()-started)*1000)}),flush=True)
                emitted+=len(pcm)
                yield pcm
        tail=converter.resample_chunk(np.empty(0,dtype=np.float32),last=True)
        if len(tail):
            pcm=(np.clip(tail,-1,1)*32767).astype('<i2').tobytes()
            emitted+=len(pcm); yield pcm
    if not emitted: raise ValueError('empty audio')
    print(json.dumps({'tone':tone, 'synthesis_ms':round((time.monotonic()-started)*1000),
                      'audio_ms':round(emitted/32)}, ensure_ascii=False), flush=True)

def synthesize(text,tone):
    return b''.join(synthesize_stream(text,tone,streaming=False))

class Handler(BaseHTTPRequestHandler):
    def send(self, status, body, kind='application/json'):
        self.send_response(status)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def do_GET(self):
        health=json.dumps({'ready':True,'provider':'cosyvoice','asr':f'whisper-{ASR_MODEL_NAME}','stream':True}).encode('utf-8')
        self.send(200 if self.path=='/health' else 404,health)
    def do_POST(self):
        if self.path == '/transcribe':
            try:
                self.connection.settimeout(15)
                size = int(self.headers.get('Content-Length', '0'))
                if size < 3200 or size > MAX_ASR_PCM or size % 2: raise ValueError()
                raw_pcm = self.rfile.read(size)
                if len(raw_pcm) != size: raise ValueError()
            except (ValueError, TypeError, OSError):
                return self.send(400, b'{"error":"invalid audio input"}')
            if not asr_lock.acquire(blocking=False): return self.send(429, b'{"error":"busy"}')
            try:
                text, asr_ms, audio_ms = transcribe_pcm16(raw_pcm)
                body = json.dumps({'text': text, 'asr_ms': asr_ms, 'audio_ms': audio_ms}, ensure_ascii=False).encode('utf-8')
                self.send(200, body, 'application/json')
            except Exception as exc:
                print('transcribe error:', type(exc).__name__, str(exc), flush=True)
                try: self.send(500, b'{"error":"transcribe failed"}')
                except OSError: pass
            finally: asr_lock.release()
            return
        if self.path not in ('/synthesize','/stream'): return self.send(404, b'{}')
        try:
            self.connection.settimeout(10)
            size = int(self.headers.get('Content-Length', '0'))
            if size < 1 or size > 8192: raise ValueError()
            data = json.loads(self.rfile.read(size))
            text, tone = data['text'], data.get('tone', 'calm')
            if not isinstance(text, str) or not text.strip() or len(text)>120 or tone not in INSTRUCTIONS:
                raise ValueError()
        except (ValueError, TypeError, KeyError, OSError):
            return self.send(400, b'{"error":"invalid input"}')
        if not tts_lock.acquire(blocking=False): return self.send(429, b'{"error":"busy"}')
        streaming=False
        try:
            if self.path=='/stream':
                self.send_response(200)
                self.send_header('Content-Type','application/x-iotlab-pcm-stream')
                self.send_header('Connection','close')
                self.end_headers()
                streaming=True
                disconnected=False
                for pcm in synthesize_stream(text,tone):
                    # Drain inference on client disconnect so upstream releases per-call GPU state.
                    if not disconnected:
                        try:
                            self.wfile.write(struct.pack('<I',len(pcm))+pcm)
                            self.wfile.flush()
                        except OSError:
                            disconnected=True
                if not disconnected:
                    self.wfile.write(struct.pack('<I',0)); self.wfile.flush()
                self.close_connection=True
            else:
                pcm = synthesize(text, tone)
                self.send(200, pcm, 'application/octet-stream')
        except Exception as exc:
            print('synthesis error:', type(exc).__name__, str(exc), flush=True)
            try:
                if not streaming: self.send(500, b'{"error":"synthesis failed"}')
                self.close_connection=True
            except OSError: pass
        finally: tts_lock.release()

if __name__ == '__main__':
    torch.set_num_threads(4)
    if not torch.cuda.is_available(): raise RuntimeError('CUDA GPU unavailable')
    print('Loading CosyVoice on', torch.cuda.get_device_name(0), flush=True)
    model = AutoModel(model_dir=str(ROOT/'model'), fp16=True)
    for tone, instruction in INSTRUCTIONS.items():
        model.add_zero_shot_spk(instruction, str(ROOT/'CosyVoice/asset/zero_shot_prompt.wav'), tone)
    synthesize('你好，我准备好了。', 'calm')
    print(f'Loading Whisper ({ASR_MODEL_NAME}) on CUDA...', flush=True)
    asr_model = whisper.load_model(ASR_MODEL_NAME, device='cuda')
    transcribe_pcm16(bytes(16000 * 2))
    print('READY http://127.0.0.1:9880 (TTS stream + ASR)', flush=True)
    ThreadingHTTPServer(('127.0.0.1', 9880), Handler).serve_forever()

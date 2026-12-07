"""Exercise the production HTTP handler without loading GPU model dependencies."""
import ast
import io
import json
from pathlib import Path
import threading
import time
import unittest
from unittest.mock import Mock
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import urllib.request
import urllib.error

SOURCE = Path('D:/iot-lab/local-tts/cosy_server.py')

class AsrBusyLatencyTests(unittest.TestCase):
    def setUp(self):
        tree = ast.parse(SOURCE.read_text(encoding='utf-8-sig'))
        handler_node = next(n for n in tree.body if isinstance(n, ast.ClassDef) and n.name == 'Handler')
        self.lock = threading.Lock()
        self.transcribe = Mock(return_value=('你好', 12, 100))
        namespace = dict(BaseHTTPRequestHandler=BaseHTTPRequestHandler, json=json,
                         asr_lock=self.lock, tts_lock=threading.Lock(), MAX_ASR_PCM=640000, transcribe_pcm16=self.transcribe)
        exec(compile(ast.Module(body=[handler_node], type_ignores=[]), str(SOURCE), 'exec'), namespace)
        handler = namespace['Handler']
        handler.log_message = lambda *args: None
        self.server = ThreadingHTTPServer(('127.0.0.1', 0), handler)
        self.worker = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.worker.start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)

    def post(self):
        req = urllib.request.Request(f'http://127.0.0.1:{self.server.server_port}/transcribe', data=bytes(3200))
        with urllib.request.urlopen(req, timeout=2) as response:
            return json.loads(response.read())

    def test_busy_returns_without_waiting_for_model(self):
        self.lock.acquire()
        try:
            start = time.monotonic()
            with self.assertRaises(urllib.error.HTTPError) as error:
                self.post()
            self.assertEqual(error.exception.code, 429)
            self.assertLess(time.monotonic()-start, 1)
            self.transcribe.assert_not_called()
        finally:
            self.lock.release()

    def test_idle_transcribes_and_releases_model(self):
        self.assertEqual(self.post()['text'], '你好')
        self.assertTrue(self.lock.acquire(timeout=.5))
        self.lock.release()
        self.transcribe.assert_called_once_with(bytes(3200))

    def test_failure_releases_model(self):
        self.transcribe.side_effect = RuntimeError('test')
        with self.assertRaises(urllib.error.HTTPError) as error:
            self.post()
        self.assertEqual(error.exception.code, 500)
        self.assertTrue(self.lock.acquire(timeout=.5))
        self.lock.release()

if __name__ == '__main__':
    unittest.main()

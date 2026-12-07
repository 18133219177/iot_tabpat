import io
import struct
import unittest
import wave
import zlib
import threading
import speech


def wav_bytes(rate=16000, channels=1, width=2, pcm=b'\x00\x01' * 100):
    out = io.BytesIO()
    with wave.open(out, 'wb') as w:
        w.setparams((channels, width, rate, 0, 'NONE', 'not compressed'))
        w.writeframes(pcm)
    return out.getvalue()


class SpeechTest(unittest.TestCase):
    def test_non_object_status_does_not_kill_mqtt_callback(self):
        service = speech.SpeechService.__new__(speech.SpeechService)
        service.lock = threading.Lock()
        service.active = {'dev':'test','id':42}
        for raw in ('[]', 'null', '"text"', '1'):
            service.on_status('test', raw)

    def test_exact_pcm_and_crc_across_chunk_boundary(self):
        pcm = bytes(range(256)) * 100
        packets = list(speech.audio_packets(pcm, 42))
        self.assertEqual(pcm, b''.join(p[20:] for p in packets))
        offset = 0
        for packet in packets:
            self.assertEqual((b'TTS1',42,offset,len(pcm),zlib.crc32(pcm)), struct.unpack('<4sIIII',packet[:20]))
            self.assertLessEqual(len(packet),8020)
            offset += len(packet)-20

    def test_reject_empty_odd_and_oversized_pcm(self):
        for pcm in (b'', b'x', b'\0' * (1440000+2)):
            with self.assertRaises(ValueError): list(speech.audio_packets(pcm, 1))

    def test_wav_preserves_samples_and_rejects_wrong_format(self):
        self.assertEqual(b'\x00\x01'*100, speech.read_pcm(wav_bytes()))
        for kwargs in ({'rate':22050},{'channels':2},{'width':1}):
            with self.assertRaises(ValueError): speech.read_pcm(wav_bytes(**kwargs))

    def test_clean_text_keeps_chinese_and_removes_markup_emoji(self):
        self.assertEqual('你好，温度31°C。', speech.spoken_text('**你好**，温度31°C。💕'))


if __name__ == '__main__': unittest.main()

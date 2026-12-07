import struct,sys,unittest,zlib
from unittest.mock import Mock,patch
sys.path.insert(0,'D:/iot-lab/ai-gateway')
import local_asr as a

PCM=struct.pack('<h',1234)*8000
def packet(ident,offset,data,total=len(PCM),crc=None):
    return struct.pack('<4sIIII',b'MIC1',ident,offset,total,zlib.crc32(PCM) if crc is None else crc)+data

class MicPacketTests(unittest.TestCase):
    def setUp(self):
        with patch('threading.Thread.start'):self.r=a.MicReceiver(Mock(),Mock(),Mock())
        self.addCleanup(self.r.closed.set)
    def send(self,*args,**kwargs):self.r.on_packet('d',packet(*args,**kwargs))
    def assert_rejected(self):
        self.assertFalse('d' in self.r.active)
        self.assertEqual(self.r.on_status.call_args.args[1]['status'],'error')
    def test_out_of_order_exact_duplicates_deliver_once(self):
        with patch('threading.Thread') as thread:
            self.send(1,8000,PCM[8000:]);self.send(1,8000,PCM[8000:])
            self.send(1,0,PCM[:8000]);self.send(1,0,PCM[:8000])
        thread.assert_called_once()
        self.assertEqual(thread.call_args.kwargs['args'],('d',1,PCM))
    def test_overlap_is_rejected_before_completion(self):
        self.send(1,0,PCM[:8000]);self.send(1,4000,PCM[4000:10000])
        self.assert_rejected()
    def test_changed_duplicate_payload_is_rejected(self):
        self.send(1,0,PCM[:8000]);self.send(1,0,bytes(8000))
        self.assert_rejected()
    def test_changed_duplicate_length_is_rejected(self):
        self.send(1,0,PCM[:8000]);self.send(1,0,PCM[:4000])
        self.assert_rejected()
    def test_invalid_other_id_preserves_current_recording(self):
        self.send(1,0,PCM[:8000])
        self.send(2,1,b'12')
        with patch('threading.Thread') as thread:self.send(1,8000,PCM[8000:])
        thread.assert_called_once()
        self.assertEqual(thread.call_args.kwargs['args'],('d',1,PCM))
    def test_oversized_packet_is_rejected(self):
        with patch('threading.Thread') as thread:self.send(1,0,PCM)
        thread.assert_not_called();self.assert_rejected()

if __name__=='__main__':unittest.main()

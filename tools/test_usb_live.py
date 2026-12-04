"""Host-side wire-format regression; no HID devices or account required."""
import struct
import unittest
from usb_live import decode


class WireTest(unittest.TestCase):
    def sample(self):
        p=bytearray([255]*64)
        p[:12]=b"\x01QDU1\x01"+bytes((2,2,2,1,7,1))
        struct.pack_into("<4I",p,12,10,2,3100,14250)
        struct.pack_into("<18H",p,28,3840,2160,3000,3000,2500,165,3,7,15,5,60,0,1,65535,1235,340,100,0)
        return p

    def test_numeric_only(self):
        d=decode(self.sample())
        self.assertEqual(decode(list(self.sample())),d)
        self.assertEqual((d["decoder"],d["codec"],d["backend"]),("NVTEGRA","HEVC","OpenGL"))
        self.assertEqual((d["decode_fps"],d["present_fps"],d["gap_ms"],d["position_s"]),(30,25,165,14.25))
        self.assertEqual((d["decoder_drops"],d["copy_ms"],d["MBps"]),(0,None,12.35))
        self.assertTrue(d["tegra_seen"] and d["window"])

    def test_missing(self):
        p=self.sample()
        p[24:]=b"\xff"*40
        d=decode(p)
        self.assertIsNone(d["present_fps"])
        self.assertIsNone(d["position_s"])
        self.assertIsNone(d["cache_s"])

    def test_reject_unrelated_or_truncated(self):
        for p in (bytes(64),self.sample()[1:],self.sample()+b"\x00"):
            with self.assertRaises(ValueError): decode(p)


if __name__=="__main__":
    unittest.main()

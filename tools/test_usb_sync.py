"""Check signed timestamps, same-PTS comparison and drop accounting without hardware."""
import struct
import unittest
from usb_sync import assess,frame,paired,summary

class Timeline(unittest.TestCase):
    def test_wire(self):
        raw=bytearray(64);raw[:6]=bytes([4])+b"QDF1"+bytes([3])
        struct.pack_into("<HH",raw,6,0,1);struct.pack_into("<q11i",raw,12,90000000,80000000,79990000,-24000,-18000,-15000,-12000,-2000,3000,3000,40000,8)
        r=frame(list(raw),4);self.assertEqual(r["queue_minus_plan_us"],-18000);self.assertEqual(r["swap_minus_plan_us"],3000)
        h=bytearray(64);h[:8]=bytes([2])+b"QDS1"+bytes([3,1,0]);struct.pack_into("<6i",h,8,2,8,9,1,40000000,0)
        rows=[r.copy(),{**r,"video_us":119960000,"index":1,"swap_minus_plan_us":None,"render_minus_plan_us":None}]
        s=assess(summary(h,2),rows);self.assertEqual((s["new_swaps"],s["vo_drops"],s["before_libmpv"],s["libmpv_render_timeouts"]),(1,1,0,1))
        self.assertEqual(s["reported_vs_actual_ms"]["p50"],0)
        with self.assertRaises(ValueError):paired(rows,rows[::-1])
        with self.assertRaises(ValueError):assess({**summary(h,2),"invalid":True},rows)
    def test_reject_wrong_device(self):
        with self.assertRaises(ValueError):frame(bytes(64),4)
        with self.assertRaises(ValueError):summary(bytes(64),2)
if __name__=="__main__":unittest.main()

"""Read only the private GL Sync HID. No USB output reports, sockets or Switch filesystem."""
import argparse
import csv
import json
import statistics
import struct
import time
from pathlib import Path
from usb_live import decode as decode_live

MISSING=-(1<<31)
FIELDS="video_us audio_us audio_sample_minus_plan_us queue_minus_plan_us wake_minus_plan_us render_minus_plan_us render_end_minus_plan_us swap_minus_plan_us report_minus_plan_us duration_us vo_drop_total_at_queue".split()

def packet(raw,i,signature):
    b=bytes(raw)
    if len(b)!=64 or b[0]!=i or b[1:5]!=signature:raise ValueError("诊断接口数据格式不符")
    return b

def summary(raw,i):
    b=packet(raw,i,b"QDS1")
    count,first,last,timeouts,us,overflow=struct.unpack_from("<6i",b,8)
    return dict(phase=b[5],ended=bool(b[6]),invalid=bool(b[7]),frames=count,
                drop_start=first,drop_end=last,libmpv_timeouts=timeouts,
                wall_us=None if us==MISSING else us,overflow=overflow,stop_reason=b[32],primed=bool(b[33]))

def frame(raw,i):
    b=packet(raw,i,b"QDF1")
    index,count=struct.unpack_from("<HH",b,6)
    plan,=struct.unpack_from("<q",b,12)
    vals=struct.unpack_from("<11i",b,20)
    return dict(index=index,count=count,plan_mpv_us=None if plan==-(1<<63) else plan,
                **{k:None if v==MISSING else v for k,v in zip(FIELDS,vals)})

def assess(s,rows):
    if (s["phase"]!=3 or s["invalid"] or not s["ended"] or s["overflow"] or not s["wall_us"]
        or not 0<s["wall_us"]<90000000 or len(rows)!=s["frames"] or len(rows)<2):
        raise ValueError("不是一趟完整有效的测试")
    if [r["index"] for r in rows]!=list(range(len(rows))) or any(r["plan_mpv_us"] is None for r in rows):
        raise ValueError("逐帧数据不完整或时钟未知")
    if s["drop_end"]<s["drop_start"] or s["drop_start"]<0:raise ValueError("丢帧计数在本段内被重置")
    pts=[r["video_us"] for r in rows]
    if None in pts or not 80000000<=pts[0]<=80100000 or not 119900000<=pts[-1]<120000000 or sorted(set(pts))!=pts:
        raise ValueError("媒体时间未覆盖匹配的连续区间")
    swaps=[r for r in rows if r["swap_minus_plan_us"] is not None]
    rendered=[r for r in rows if r["render_minus_plan_us"] is not None]
    start=s["drop_start"];end=s["drop_end"];timeout=s["libmpv_timeouts"]
    if not 0<=timeout<=end-start:raise ValueError("丢帧分类在边界处不一致，不能推断")
    def quantiles(v):
        v=sorted(v)
        if not v:return None
        return dict(n=len(v),p50=round(statistics.median(v),2),p95=round(v[(95*len(v)+99)//100-1],2),max=round(v[-1],2))
    def ms(k):return quantiles([r[k]/1000 for r in rows if r[k] is not None])
    real_swaps=sorted(r["plan_mpv_us"]+r["swap_minus_plan_us"] for r in swaps)
    gap=[(b-a)/1000 for a,b in zip(real_swaps,real_swaps[1:])]
    audio=[(r["audio_us"]-r["video_us"]-r["audio_sample_minus_plan_us"])/1000 for r in rows
           if r["audio_us"] is not None and r["audio_sample_minus_plan_us"] is not None]
    missed=[r for r in rows if r["render_minus_plan_us"] is None]
    return dict(queued=len(rows),new_swaps=len(swaps),elapsed_s=s["wall_us"]/1e6,
        actual_fps=round(len(swaps)*1e6/s["wall_us"],3),vo_drops=end-start,
        swap_span_fps=round((len(real_swaps)-1)*1e6/(real_swaps[-1]-real_swaps[0]),3)
            if len(real_swaps)>1 and real_swaps[-1]>real_swaps[0] else None,
        new_picture_gap_ms=quantiles(gap),
        before_libmpv=end-start-timeout,libmpv_render_timeouts=timeout,
        never_rendered=len(rows)-len(rendered),rendered_not_swapped=len(rendered)-len(swaps),
        already_expired_at_queue=sum(r["duration_us"]>=0 and r["queue_minus_plan_us"]>r["duration_us"] for r in rows),
        expired_unrendered=sum(r["duration_us"]>=0 and r["queue_minus_plan_us"]>r["duration_us"] for r in missed),
        never_rendered_queue_ms=quantiles([r["queue_minus_plan_us"]/1000 for r in missed]),
        render_to_swap_ms=quantiles([(r["swap_minus_plan_us"]-r["render_minus_plan_us"])/1000 for r in swaps if r["render_minus_plan_us"] is not None]),
        queue_ms=ms("queue_minus_plan_us"),render_start_ms=ms("render_minus_plan_us"),actual_swap_ms=ms("swap_minus_plan_us"),
        reported_vs_actual_ms=quantiles([(r["report_minus_plan_us"]-r["swap_minus_plan_us"])/1000 for r in swaps if r["report_minus_plan_us"] is not None]),
        audio_minus_video_at_target_ms=quantiles(audio))

def paired(a,b):
    if [x["video_us"] for x in a]!=[x["video_us"] for x in b]:raise ValueError("两趟的逐帧媒体 PTS 不相同，不作同片比较")

def write_json(path,obj):
    path.write_text(json.dumps(obj,ensure_ascii=False,indent=2,allow_nan=False)+"\n",encoding="utf-8")

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out",type=Path,required=True);ap.add_argument("--wait",type=int,default=180)
    args=ap.parse_args()
    if not 5<=args.wait<=360:ap.error("等候限 5–360 秒")
    import hid
    args.out.mkdir(parents=True,exist_ok=False)
    deadline=time.monotonic()+args.wait
    while True:
        ds=[d for d in hid.enumerate(0x1209,1) if d.get("product_string")=="QuarkDriveNX GL Sync 2" and d.get("usage_page")==0xff61 and d.get("usage")==49]
        if len(ds)==1:break
        if len(ds)>1 or time.monotonic()>deadline:raise SystemExit("未找到唯一的换帧对照版 HID")
        time.sleep(1)
    dev=hid.device();dev.open_path(ds[0]["path"])
    try:
        get=lambda i:dev.get_feature_report(i,64)
        last=None;oldseq=None;deadline=time.monotonic()+args.wait
        with (args.out/"live.ndjson").open("x",encoding="utf-8",newline="\n") as f, (args.out/"in-flight.ndjson").open("x",encoding="utf-8",newline="\n") as flight:
            while True:
                live=decode_live(get(1));a=summary(get(2),2);b=summary(get(3),3)
                if live["seq"]!=oldseq:
                    f.write(json.dumps(dict(**live,phase=a["phase"]),ensure_ascii=False)+"\n");f.flush();oldseq=live["seq"]
                if last!=a["phase"]:print("真机阶段",a["phase"],"视频位置",live["position_s"],flush=True);last=a["phase"]
                if a["phase"]==b["phase"] and a["phase"] in (3,4):break
                if a["phase"] in (1,2):
                    page=4 if a["phase"]==1 else 5;r=frame(get(page),page)
                    if r["index"]<r["count"]:
                        flight.write(json.dumps(dict(phase=a["phase"],**r))+"\n");flight.flush()
                if time.monotonic()>=deadline:raise SystemExit("有连接，但在限定时间内未取得两趟完成报告")
                time.sleep(.85)
        write_json(args.out/"run.json",dict(A=a,B=b))
        runs=[];stats={}
        for name,desc,idx in (("A",a,4),("B",b,5)):
            rows={};n=desc["frames"]
            if not 0<=n<=1536:raise ValueError("逐帧数量无效")
            for _ in range(n+8):
                if not n:break
                r=frame(get(idx),idx)
                if r['count']!=n or r['index']>=n:raise ValueError("期间数据发生变化")
                rows[r["index"]]=r
                if len(rows)==n:break
            rows=[rows[k] for k in sorted(rows)];runs.append(rows)
            with (args.out/(name+".csv")).open("x",encoding="utf-8",newline="") as f:
                w=csv.DictWriter(f,fieldnames=["index","count","plan_mpv_us",*FIELDS]);w.writeheader();w.writerows(rows)
        # Preserve BOTH raw runs before rejecting a bad clock or mismatched
        # interval. Do not silently turn such a run into a successful repair.
        if a["phase"]!=3:raise SystemExit("中止原因编号 "+str(a["stop_reason"])+"；已保存部分数据，不作修复结论")
        for name,desc,rows in (("A",a,runs[0]),("B",b,runs[1])):
            stats[name]=assess(desc,rows)
        paired(*runs);write_json(args.out/"comparison.json",stats)
        for k,v in stats.items():print(k,json.dumps(v,ensure_ascii=False),flush=True)
    finally:dev.close()

if __name__=="__main__":main()

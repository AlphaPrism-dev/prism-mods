import csv, io, math, sys, tempfile, unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from host import Host,DEFAULT
from capture import Synthetic,USB,run,histogram,shutter_index,av_index,iso_index
from PIL import Image

class Controller(unittest.TestCase):
    def setUp(self):
        self.h=Host()
        self.h.start(DEFAULT,18,0,12)
    def claim(self):
        h=self.h
        token=h.claim(*(int(h.val(k)) for k in ("due","si","ii","av")),1)
        self.assertGreater(token,0)
        return token
    def submit(self,lum=0.0,clip=0):
        self.assertEqual(1,self.h.observe(self.claim(),lum,0.,clip))
    def test_stable(self):
        for i in range(900):self.submit(.1)
        self.assertEqual(self.h.val("si"),18)
        self.assertEqual(self.h.val("ii"),0)
        self.assertEqual(self.h.val("phase"),4)
        self.assertEqual(self.h.val('count'),900)
    def test_guard(self):
        self.submit()
        for _ in range(9):self.submit(0,14)
        self.assertGreater(self.h.val('guard'),.5)
        for _ in range(15):self.submit(0,0)
        self.assertEqual(self.h.val('guard'),0)
    def arm(self):
        self.h.off(0)
        self.assertEqual(self.h.setup(*DEFAULT),1)
    def test_custom_take(self):
        h=self.h
        self.arm()
        self.assertEqual(h.frame_count(1),1)
        self.assertEqual(h.start_delay(359999),1)
        self.assertEqual(h.begin(18,0,12),1)
        self.assertEqual(h.val("due"),359999000)
        self.assertEqual(h.claim(359998999,18,0,12,1),0)
        self.submit()
        self.assertEqual((h.val("phase"),h.val("count")),(4,1))
        self.arm()
        self.assertEqual((h.val("due"),h.val("goal")),(0,900))
        self.assertEqual(h.frame_count(9999),1)
        self.assertEqual(h.begin(18,0,12),1)
        for _ in range(9999): self.submit()
        self.assertEqual((h.val("phase"),h.val("due")),(4,9998*5000))
    def test_delay_does_not_extend_trigger_tolerance(self):
        h=self.h
        self.arm()
        self.assertEqual(h.start_delay(10),1)
        self.assertEqual(h.begin(18,0,12),1)
        self.assertEqual(h.claim(10501,18,0,12,1),-10)
        self.assertEqual(h.val("count"),0)
    def test_override_validation(self):
        h=self.h
        for fn,args in [(h.frame_count,(0,)),(h.frame_count,(10000,)),(h.start_delay,(-1,)),
                        (h.start_delay,(360000,)),(h.ramp_params,(-1,9,21)),(h.ramp_params,(4,9,21)),
                        (h.ramp_params,(2,-1,21)),(h.ramp_params,(2,9,31)),(h.ramp_params,(2,21,9))]:
            self.arm()
            self.assertEqual(fn(*args),-1)
        for fn,args in [(h.frame_count,(1,)),(h.start_delay,(5,)),(h.ramp_params,(2,9,21))]:
            h.off(0)
            self.assertEqual(fn(*args),0)
            for pending in [False,True]:
                h.start(DEFAULT,18,0,12)
                if pending:self.claim()
                self.assertEqual(fn(*args),-8)
        for av in [8,22]:
            self.arm()
            self.assertEqual(h.ramp_params(2,9,21),1)
            self.assertEqual(h.begin(18,0,av),-2)
        self.arm()
        self.assertEqual(h.ramp_params(2,9,21),1)
        self.assertEqual(h.begin(18,0,12),1)
        self.assertEqual(h.claim(0,18,0,11,1),-9)
    def test_ramp_order_and_limits(self):
        # A 1 s ceiling leaves one shutter step at dusk. At dawn there
        # is one ISO step. The next change exposes the allocation order.
        h=self.h
        for mode in range(4):
            for rising in (False,True):
                self.arm()
                self.assertEqual(h.shutter_limit(0),1)
                self.assertEqual(h.ramp_params(mode,11,13),1)
                self.assertEqual(h.begin(38,int(rising),12),1)
                moves=[]
                for j in range(120):
                    before=[h.val(f) for f in ("si","ii","av")]
                    self.submit((7 if rising else -8) if j else 0)
                    for field,old in zip(("si","ii","av"),before):
                        if h.val(field)!=old:moves.append(field)
                    self.assertTrue(11<=h.val("av")<=13)
                    self.assertTrue(0<=h.val("ii")<=18)
                    self.assertLessEqual(h.val("si"),39)
                expected=["si","av","ii"] if mode>=2 else ["si","ii"]
                if rising: expected.reverse()
                self.assertEqual(moves[:len(expected)],expected)
                self.assertEqual(h.val("av"),(13 if rising else 11) if mode>=2 else 12)
    def test_balanced_remembers_last_control(self):
        h=self.h
        for mode,second in enumerate(["si","ii","si","av"]):
            self.arm()
            self.assertEqual(h.ramp_params(mode,9,21),1)
            self.assertEqual(h.begin(18,0,12),1)
            moves=[]
            for j in range(30):
                before=h.snapshot()
                self.submit(-8 if j else 0)
                moves.extend(k for k in ("si","ii","av") if before[k]!=h.val(k))
            self.assertEqual(moves[:3],["si",second,"si"])
    def test_sunset_sunrise(self):
        for rising in (True,False):
            for adaptive in [0,1]:
                h=self.h
                h.start([adaptive]+DEFAULT[1:],*( (45,15,12) if rising else (18,0,12) ))
                t=0
                for j in range(900):
                    s=h.snapshot()
                    self.assertEqual(t,s['due'])
                    self.assertLessEqual(h.us(int(s['si'])),(s['interval']-s['reserve'])*1000)
                    self.assertLessEqual(s['ii'],18)
                    self.assertEqual(s['av'],12)
                    if not adaptive:self.assertEqual(s['interval'],5000)
                    if j<899:t+=s['interval']
                    light=(-3+14*j/899) if rising else (11-14*j/899)
                    self.submit(max(-8,min(7,light-s['ev'])))
                    self.assertLessEqual(abs(h.val('rate')),30)
                if rising:
                    self.assertEqual(h.val('ii'),0);self.assertLess(h.val('si'),24)
                else:
                    self.assertGreater(h.val('ii'),0);self.assertGreaterEqual(h.val('si'),45)
    def test_duplicate_and_cancel(self):
        h=self.h
        ticket=self.claim()
        self.assertEqual(0,h.claim(0,18,0,12,1))
        h.off(0)
        self.assertEqual(0,h.observe(ticket,0,0,0))
        self.assertEqual(h.val("count"),0)
        h.start(DEFAULT,18,0,12)
        current=self.claim()
        self.assertGreater(current,ticket)
        self.assertEqual(0,h.meter(ticket))
        self.assertEqual(0,h.capture_failed(ticket))
        self.assertEqual(1,h.observe(current,.1,0,0))
        self.assertEqual(h.val("count"),1)
    def test_out_of_order(self):
        self.assertEqual(-5,self.h.observe(self.claim()+1,0,0,0))
    def test_bad_histogram(self):
        h=self.h
        self.assertEqual(-6,h.meter(self.claim()))
        self.setUp()
        ticket=self.claim()
        h.bins()[30]=100_000_000
        h.bins()[31]=1
        self.assertEqual(-6,h.meter(ticket))
        for bad in [math.inf,math.nan,8,-9]:
            self.setUp()
            self.assertEqual(-6,self.h.observe(self.claim(),bad,0,0))
    def test_unavailable_meter_recovers_and_stops_after_three(self):
        h=self.h
        previous=h.snapshot()
        for _ in range(2):
            self.assertEqual(h.hold_meter(self.claim()),1)
            self.assertEqual(h.val("history"),0)
            for key in ("si","ii","av","ramp"):
                self.assertEqual(h.val(key),previous[key])
        self.submit(.6)
        self.assertAlmostEqual(h.val("target"),previous["ramp"])
        self.assertEqual(h.val("history"),1)
        for _ in range(2):
            self.assertEqual(h.hold_meter(self.claim()),1)
        self.assertEqual(h.hold_meter(self.claim()),-12)
        self.assertEqual(h.val("skipped_meters"),5)
        self.assertEqual(h.val("count"),6)
    def test_late(self):
        self.submit()
        self.assertEqual(0,self.h.claim(4999,18,0,12,1))
        self.assertEqual(-10,self.h.claim(5501,18,0,12,1))
        self.assertEqual(5,self.h.val('phase'))
    def test_reject_unsafe(self):
        with self.assertRaises(ValueError):self.h.start(DEFAULT,54,0,12)
        with self.assertRaises(ValueError):self.h.start([1,5,0,0,0,0,0,1],18,0,12)
        with self.assertRaises(ValueError):self.h.start(DEFAULT,0,24,12)
        with self.assertRaises(ValueError):self.h.start([0,0,2,0,1,0,1,3],18,0,12)
        with self.assertRaisesRegex(ValueError,"opening shutter too slow"):
            self.h.start(DEFAULT,41,0,12,shutter_cap=0)
    def test_shutter_ceiling_and_exposure_order(self):
        h=self.h
        options=[1,3,5,5,3,3,1,1]
        for rising in (False,True):
            h.start(options,*( (39,18,12) if rising else (18,0,12) ),shutter_cap=0)
            saw_iso_change=False
            saw_limit=False
            trends=set()
            for j in range(1800):
                row=h.snapshot()
                scene=(-7+18*j/1799) if rising else (11-18*min(j/1000,1))
                self.submit(max(-8,min(7,scene-row["ev"])))
                next_s,next_i=h.val("si"),h.val("ii")
                self.assertLessEqual(h.us(int(next_s)),1000000)
                self.assertLessEqual(next_i,18)
                self.assertEqual(h.val("av"),12)
                if rising and next_s<row["si"]: self.assertEqual(next_i,0)
                if not rising and next_i>row["ii"]: self.assertEqual(next_s,39)
                saw_iso_change |= next_i!=row["ii"]
                saw_limit |= bool(h.val("limited"))
                trends.add(h.val("trend"))
            self.assertTrue(saw_iso_change)
            self.assertIn(1 if rising else -1,trends)
            if not rising:
                self.assertEqual((h.val("si"),h.val("ii")),(39,18))
                self.assertTrue(saw_limit)
    def test_cloud_transient_and_bounded_history(self):
        h=self.h
        h.start([0,0,2,5,3,3,1,0],18,0,12)
        history=0
        min_shutter=max_shutter=18
        starting_ev=h.val("ev")
        for j in range(1800):
            cloud=-1.3*math.exp(-((j-360)/45)**2)-.5*math.exp(-((j-800)/60)**2)
            light=starting_ev+cloud
            self.submit(light-h.val("ev"),24 if 700<=j<709 else 0)
            history=max(history,h.val("history"))
            min_shutter=min(min_shutter,h.val("si"))
            max_shutter=max(max_shutter,h.val("si"))
        self.assertEqual(history,240)
        self.assertEqual(h.val("guard"),0)
        self.assertAlmostEqual(h.val("ev"),starting_ev,delta=.34)
        self.assertLessEqual(max_shutter-min_shutter,8)
    def test_clock_and_pending_deadline(self):
        h=self.h
        self.assertEqual(h.check_time(150),1)
        self.assertEqual(h.check_time(149),-4)
        h.start(DEFAULT,18,0,12)
        ticket=self.claim()
        self.assertEqual(h.check_time(5500),1)
        self.assertEqual(h.check_time(5501),-11)
        self.assertEqual(h.observe(ticket,0,0,0),0)
        self.assertEqual(h.val("count"),0)
    def test_readback(self):
        for cmd in [(18,0,12,0),(18,0,13,1),(19,0,12,1),(18,1,12,1)]:
            self.setUp();self.assertEqual(-9,self.h.claim(0,*cmd))
    def test_conflict(self):
        self.assertEqual(-8,self.h.setup(*DEFAULT))
    def test_parsing(self):
        h=self.h
        for x,idx in [('1/125',18),('0.5s',36),('4"',45),('1/8000',0)]:self.assertEqual(idx,shutter_index(x,h))
        self.assertEqual(12,av_index("f/4.0"));self.assertEqual(18,iso_index("ISO 6400",h))
        with self.assertRaises(ValueError):iso_index("auto",h)
        with self.assertRaises(ValueError):shutter_index("bulb",h)
    def test_jpeg_and_metadata(self):
        import piexif
        for rise in (False,True):
            h=self.h
            with tempfile.TemporaryDirectory() as td:
                folder=Path(td)/"take"
                run(h,Synthetic(h,rise),[1,3,2,1,3,3,1,1],folder)
                with (folder/"frames.csv").open() as f:frames=list(csv.DictReader(f))
                self.assertEqual(len(frames),120)
                values=set()
                for f in frames:
                    pic=folder/f['file']
                    x=piexif.load(str(pic))["Exif"]
                    self.assertEqual(x[34850],1); self.assertEqual(x[41986],1)
                    self.assertEqual(x[34855],int(f['ISO']))
                    n,d=x[33434];self.assertEqual(round(n/d*1e6),int(f['shutter_us']))
                    values.add((n,d,x[34855]))
                self.assertGreater(len(values),1)
                with self.assertRaises(FileExistsError):run(h,Synthetic(h),DEFAULT,folder)
    def test_broken_driver(self):
        with tempfile.TemporaryDirectory() as td:
            h=self.h;cam=Synthetic(h);cam.capture=lambda s:b'not a jpeg'
            with self.assertRaises(ValueError):run(h,cam,DEFAULT,Path(td)/"bad")
            self.assertEqual(h.val('count'),0)
    def test_card_lag(self):
        with tempfile.TemporaryDirectory() as td:
            h=self.h
            cam=Synthetic(h)
            original=cam.capture
            now=100.0
            def late_capture(plan):
                nonlocal now
                now+=5.501
                return original(plan)
            cam.capture=late_capture
            out=Path(td)/"late"
            with self.assertRaisesRegex(RuntimeError,"processing deadline"):
                run(h,cam,DEFAULT,out,True,clock=lambda:now)
            self.assertEqual(h.val('count'),0)
            self.assertTrue((out/'HG00001.JPG').exists())
            self.assertIn('capture or processing deadline missed',(out/'frames.csv').read_text())
    def test_delayed_meter_and_early_wakeup(self):
        h=self.h
        cam=Synthetic(h)
        now=200.0
        calls=0
        sleeps=[]
        def meter(data):
            nonlocal now,calls
            calls+=1
            if calls==1:
                now+=.8
                return None
            now+=.3
            return histogram(data)
        def sleep(seconds):
            nonlocal now
            sleeps.append(seconds)
            now+=seconds/2 if len(sleeps)==1 else seconds
        with tempfile.TemporaryDirectory() as td:
            out=Path(td)/"take"
            run(h,cam,DEFAULT,out,True,limit=2,clock=lambda:now,sleep=sleep,meter=meter)
            with (out/'frames.csv').open() as source: rows=list(csv.DictReader(source))
        self.assertEqual([r['elapsed_ms'] for r in rows],['0','5000'])
        self.assertEqual([r['meter_status'] for r in rows],['unavailable','ok'])
        self.assertEqual(len(sleeps),2)
        self.assertEqual(cam.read(),cam.original)
    def test_overdue_exposure_command_skips_second_trigger(self):
        h=self.h
        cam=Synthetic(h)
        now=300.0
        calls=0
        apply=cam.apply
        def delayed_apply(shutter,iso):
            nonlocal now,calls
            calls+=1
            apply(shutter,iso)
            if calls==2:
                cam.current=(22,1,cam.original[2])
                now+=5.501
        cam.apply=delayed_apply
        with tempfile.TemporaryDirectory() as td:
            out=Path(td)/"late"
            with self.assertRaisesRegex(RuntimeError,"overdue trigger"):
                run(h,cam,DEFAULT,out,True,clock=lambda:now)
            self.assertEqual(len(list(out.glob('*.JPG'))),1)
        self.assertEqual(cam.read(),cam.original)
    def test_preview_processing_timeout_stops_and_keeps_jpeg(self):
        h=self.h
        cam=Synthetic(h)
        now=300.0
        def slow_meter(data):
            nonlocal now
            now+=5.501
            return histogram(data)
        with tempfile.TemporaryDirectory() as td:
            out=Path(td)/"slow-meter"
            with self.assertRaisesRegex(RuntimeError,"processing deadline"):
                run(h,cam,DEFAULT,out,True,clock=lambda:now,meter=slow_meter)
            self.assertEqual(len(list(out.glob('*.JPG'))),1)
            self.assertEqual(h.val('count'),0)
        self.assertEqual(cam.read(),cam.original)
    def test_interruption_and_restoration_failure_both_reported(self):
        h=self.h
        cam=Synthetic(h)
        closed=[]
        def capture(plan): raise KeyboardInterrupt()
        def close():
            closed.append(True)
            raise OSError("camera disconnected")
        cam.capture=capture
        cam.close=close
        with tempfile.TemporaryDirectory() as td:
            with self.assertRaises(BaseExceptionGroup) as errors:
                run(h,cam,DEFAULT,Path(td)/"take")
        self.assertIsInstance(errors.exception.exceptions[0],KeyboardInterrupt)
        self.assertIsInstance(errors.exception.exceptions[1],OSError)
        self.assertEqual(closed,[True])
        self.assertEqual(h.val('phase'),0)
        self.assertEqual(h.val('error'),7)
    def test_usb_logic_with_double(self):
        # Exercise control selection, confirmation and restoration without hardware.
        class Dial:
            def __init__(self,k,table,value):self.k=k;self.table=table;self.v=value
            def get_value(self):return self.v
            def get_choices(self):return iter(self.table)
            def set_value(self,value):self.v=value
        class Fake:
            def __init__(self):
                self.d={"iso":Dial("iso",["100","200","400"],"100"),"speed":Dial("speed",["1/125","1/60"],"1/125"),
                    "ap":Dial("ap",[],"f/4"),"mode":Dial("mode",[],"M")}
            def get_config(self):return self
            def get_child_by_name(self,k):return self.d[k]
            def get_single_config(self,k):return self.d[k]
            def set_single_config(self,k,v):self.d[k]=v
            def exit(self):pass
        u=USB.__new__(USB);u.cam=Fake();u.h=self.h
        u.iso,u.speed,u.mode,u.av="iso","speed","mode","ap"
        u.original=u.read()
        u.original_values=("1/125","100")
        u.apply(21,3)
        self.assertEqual(u.read(),(21,3,12))
        u.cam.d["ap"].set_value("f/8")
        u.close()
        self.assertEqual(u.read(),(18,0,18))

if __name__=="__main__":unittest.main(verbosity=2)

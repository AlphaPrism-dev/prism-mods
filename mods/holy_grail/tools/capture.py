"""Time Lapse Overdrive external camera host. Default is a synthetic JPEG sequence.
--usb is explicit and must be paired with --card-raw. No camera file is deleted.
"""
from pathlib import Path
import argparse, csv, datetime, io, math, sys, time
from fractions import Fraction
from typing import Protocol
from PIL import Image, ImageChops
from host import Host, MENU, DEFAULT, SHUTTER_OPTIONS, Phase


class Camera(Protocol):
    """Adapters own a snapshot from before the run and release it on close."""

    original: tuple[int, int, int]

    def read(self) -> tuple[int, int, int]: ...
    def apply(self, shutter: int, iso: int) -> None: ...
    def capture(self, plan: dict[str, float]) -> bytes: ...
    def close(self) -> None: ...

def histogram(data):
    with Image.open(io.BytesIO(data)) as im:
        if im.format!="JPEG": raise RuntimeError("Expected a JPEG from PC Remote. Keep RAW on the card.")
        im.draft("RGB",(640,420))
        im.thumbnail((640,420))
        r,g,b=im.convert("RGB").split()
        return ImageChops.lighter(ImageChops.lighter(r,g),b).histogram()

def nearest(value,options,tolerance=.12):
    if not math.isfinite(value) or value<=0: raise ValueError("Expected a positive setting")
    diff,k=min((abs(math.log2(x/value)),i) for i,x in enumerate(options))
    if diff>tolerance: raise ValueError("Setting outside supported 1/3-stop ladder: "+str(value))
    return k

def shutter_index(raw,h):
    s=str(raw).strip().lower().replace('"','').replace('sec','').strip().rstrip("s").strip()
    return nearest(float(Fraction(s))*1e6,[h.us(i) for i in range(55)])

def iso_index(raw,h):
    s=str(raw).lower().replace("iso","").strip()
    return nearest(float(s),[h.iso(i) for i in range(25)],.03)

def av_index(raw):
    f=float(str(raw).lower().lstrip('f/').strip())
    return nearest(f,[2**(i/6) for i in range(31)],.07)

class USB:
    """Only ordinary libgphoto2 PC Control operations. No Sony firmware changes."""
    def __init__(self,h):
        import gphoto2 as gp
        self.h=h;self.gp=gp;self.cam=gp.Camera()
        choices=list(gp.Camera.autodetect())
        if len(choices)!=1 or choices[0][0] not in ("Sony Alpha-A7 III (PC Control)","Sony Alpha-A7III (Control)"):
            raise RuntimeError("Connect exactly one Sony A7 III in PC Remote mode. Found "+repr([x[0] for x in choices]))
        self.cam.init()
        try:
            group=self.cam.get_config()
            self.speed=self.key(group,["shutterspeed","shutterspeed2"])
            self.iso=self.key(group,["iso"])
            self.av=self.key(group,["f-number","fnumber","aperture"])
            self.mode=self.key(group,["expprogram","exposureprogram","autoexposuremode"])
            self.original_values=(group.get_child_by_name(self.speed).get_value(),
                                  group.get_child_by_name(self.iso).get_value())
            self.original=self.read(group)
            self.current=self.original
        except BaseException:
            self.cam.exit()
            raise
    def key(self,root,keys):
        for k in keys:
            try: root.get_child_by_name(k); return k
            except self.gp.GPhoto2Error: pass
        raise RuntimeError("Camera lacks required control: "+keys[0])
    def read(self,tree=None):
        if tree is None: tree=self.cam.get_config()
        val=lambda k:tree.get_child_by_name(k).get_value()
        mode=str(val(self.mode)).strip().lower()
        if mode not in ('m','manual','manual mode','manual exposure'): raise ValueError("Use M mode. Reported "+mode)
        return shutter_index(val(self.speed),self.h),iso_index(val(self.iso),self.h),av_index(val(self.av))
    def set_one(self,key,index,parse):
        widget=self.cam.get_single_config(key)
        for val in widget.get_choices():
            try: ok=parse(val,self.h)==index
            except (ValueError,ZeroDivisionError): continue
            if ok:
                widget.set_value(val)
                self.cam.set_single_config(key,widget)
                return
        raise RuntimeError("Camera does not offer requested "+key)
    def apply(self,s,i):
        old=self.read()
        if old[2]!=self.original[2]: raise RuntimeError("Aperture changed")
        if old[0]!=s:self.set_one(self.speed,s,shutter_index)
        if old[1]!=i:self.set_one(self.iso,i,iso_index)
        for _ in range(5):
            self.current=self.read()
            if self.current==(s,i,self.original[2]): return
            time.sleep(.08)
        raise RuntimeError("Camera did not confirm settings")
    def capture(self,ss):
        loc=self.cam.capture(self.gp.GP_CAPTURE_IMAGE)
        item=self.cam.file_get(loc.folder,loc.name,self.gp.GP_FILE_TYPE_NORMAL)
        return bytes(item.get_data_and_size())
    def close(self):
        failures=[]
        for key,value in zip((self.speed,self.iso),self.original_values):
            try:
                widget=self.cam.get_single_config(key)
                if widget.get_value()==value: continue
                widget.set_value(value)
                self.cam.set_single_config(key,widget)
                for _ in range(5):
                    if self.cam.get_single_config(key).get_value()==value: break
                    time.sleep(.08)
                else:
                    raise RuntimeError(f"Camera did not confirm restored {key}")
            except BaseException as error:
                error.add_note(f"While restoring {key}")
                failures.append(error)
        try:
            self.cam.exit()
        except BaseException as error:
            failures.append(error)
        if failures:
            raise BaseExceptionGroup("Camera restoration or disconnect failed",failures)

class Synthetic:
    """Simulated radiance chart with manual EXIF for an editor smoke test."""
    def __init__(self,h,rising=False):
        self.h=h
        self.rising=rising
        self.original=(39,9,12) if rising else (18,0,12)
        self.current=self.original
    def apply(self,s,i):self.current=(s,i,self.original[2])
    def read(self):return self.current
    def capture(self,ss):
        import piexif
        t=ss['count']/(ss['goal']-1)
        s,i,av=self.current
        h=self.h
        # A compressed twilight sweep, with a longer sweep for longer takes.
        span=min(13.0,max(2,ss['goal']*ss['interval']*.000004))
        scene=(1+span*t if self.rising else 11-span*t)
        base=103*2**((scene-ss['ev'])*.49)
        def pixel(x):return min(255,max(0,int(x+.5)))
        line=Image.new('RGB',(1,320))
        for y in range(320):
            v=base*(1.22-.56*y/319)
            line.putpixel((0,y),(pixel(v),pixel(v*.85),pixel(v*.61)))
        im=line.resize((480,320))
        stamp=(datetime.datetime(2026,1,1,6 if self.rising else 17)+datetime.timedelta(milliseconds=ss["due"])).strftime('%Y:%m:%d %H:%M:%S')
        shutter=Fraction(h.us(s),1000000).limit_denominator(1000000)
        exif=piexif.dump({"0th":{271:b"Time Lapse Overdrive",272:b"Simulated test chart",306:stamp.encode()},
            "Exif":{33434:(shutter.numerator,shutter.denominator),33437:(4,1),34850:1,34855:h.iso(i),
                    36867:stamp.encode(),41986:1,41987:1}})
        buf=io.BytesIO();im.save(buf,format="JPEG",quality=92,exif=exif)
        return buf.getvalue()
    def close(self):self.current=self.original

def run(h,camera: Camera,menu,out,live=False,limit=None,clock=time.monotonic,
        sleep=time.sleep,shutter_cap=SHUTTER_OPTIONS[1],meter=histogram):
    """Run a serialized session and restore the adapter on every exit."""
    failure=None
    epoch=None

    def elapsed():
        now=round((clock()-epoch)*1000)
        if not 0<=now<=0xffffffff:
            raise RuntimeError("Monotonic clock outside session range")
        return now

    def check_time(now):
        if h.check_time(now)!=1:
            raise RuntimeError(h.error())

    try:
        out.mkdir(parents=True,exist_ok=False)
        h.start(menu,*camera.original,shutter_cap)
        with (out/'frames.csv').open('x',newline='') as file:
            writer=csv.writer(file)
            writer.writerow(("frame,file,elapsed_ms,interval_ms,shutter_us,ISO,f_number,"
                             "ev,ramp_ev,meter_ev,rate_ev_h,limited,scheduled_ms,"
                             "delivery_ms,meter_status,trend").split(','))
            while h.val('phase')==Phase.READY:
                ss=h.snapshot()
                s,i,av,due=[int(ss[k]) for k in ('si','ii','av','due')]
                if live and epoch is not None:
                    check_time(elapsed())
                camera.apply(s,i)
                if live:
                    if epoch is None: epoch=clock()
                    now=elapsed()
                    while now<due:
                        sleep((due-now)/1000)
                        check_time(now:=elapsed())
                readback=camera.read()
                t=elapsed() if live else due
                ticket=h.claim(t,*readback,1)
                if ticket<=0: raise RuntimeError(h.error() if ticket<0 else "Trigger not ready")
                frame=int(ss["count"])+1
                try:
                    data=camera.capture(ss)
                except BaseException:
                    h.capture_failed(ticket)
                    raise
                arrival=elapsed() if live else t
                if data[:2]!=b'\xff\xd8': raise ValueError("Expected JPEG. Check PC Remote settings.")
                name=f"HG{frame:05}.JPG"
                partial=(out/name).with_suffix('.part')
                with partial.open('xb') as dst:
                    dst.write(data)
                partial.rename(out/name)
                meter_status="ok"
                try:
                    check_time(arrival)
                    bins=meter(data)
                    check_time(elapsed() if live else t)
                    if bins is None:
                        if h.hold_meter(ticket)!=1: raise RuntimeError(h.error())
                        meter_status="unavailable"
                    else:
                        h.submit(ticket,bins)
                except BaseException as error:
                    meter_status=str(error) or type(error).__name__
                    raise
                finally:
                    writer.writerow([frame,name,t,int(ss["interval"]),h.us(s),h.iso(i),
                        round(2**(av/6),2),round(ss["ev"],5),round(ss["ramp"],5),
                        round(h.val("lum"),5) if meter_status=="ok" else "",
                        round(h.val("rate"),5),int(ss["limited"]),due,arrival,meter_status,int(h.val("trend"))])
                    file.flush()
                if limit and frame>=limit: break
    except BaseException as error:
        h.fail()
        failure=error
        raise
    finally:
        h.off(0)
        try:
            camera.close()
        except BaseException as restoration:
            if failure is not None:
                raise BaseExceptionGroup("Capture and camera restoration failed",[failure,restoration]) from None
            raise

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out",type=Path,required=True,help="A new output folder")
    p.add_argument("--usb",action="store_true",help="Operate one physical Sony A7 III via PC Remote")
    p.add_argument("--card-raw",action="store_true",help="I verified PC+Camera, RAW+JPEG and transfer JPEG Only")
    p.add_argument("--sunrise",action="store_true",help="Start the simulator at night. A real sequence always meters its first frame.")
    p.add_argument("--limit",type=int,help="Stop after N images, e.g. 3 for a bench test")
    names=['mode','base','night','frames','iso','target','guard','reserve']
    for j,name in enumerate(names):
        choices=[v.split()[0].lower() for v in MENU[j][2]]
        # This adapter exposes the original fixed-aperture, immediate-start choices.
        if name in ('mode','guard'): choices=choices[:2]
        p.add_argument('--'+name,choices=choices,default=choices[1 if j==3 else DEFAULT[j]])
    caps=[value.split()[0] for value in SHUTTER_OPTIONS[2]]
    p.add_argument('--max-shutter',choices=caps,default=caps[SHUTTER_OPTIONS[1]],
                   help="Maximum shutter duration in seconds, also limited by interval and write reserve")
    a=p.parse_args()
    if a.limit is not None and a.limit<1:p.error('limit must be positive')
    if a.usb and (not a.card_raw or a.sunrise):p.error('USB needs --card-raw. --sunrise only affects simulation.')
    if a.out.exists():p.error('choose a new directory')
    cfg=[[x.split()[0].lower() for x in row[2]].index(getattr(a,k)) for row,k in zip(MENU,names)]
    h=Host()
    camera=USB(h) if a.usb else Synthetic(h,a.sunrise)
    run(h,camera,cfg,a.out,a.usb,a.limit,shutter_cap=caps.index(a.max_shutter))
    print("Wrote",int(h.val('count')),"frames in",a.out)
if __name__=='__main__':main()

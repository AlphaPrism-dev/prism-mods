"""Offline CPU test of actual GRAIL.mod in Unicorn. No firmware, firmware APIs or devices."""
from pathlib import Path
import math, struct, sys
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE
from unicorn.arm_const import (UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3,
    UC_ARM_REG_LR,UC_ARM_REG_SP,UC_ARM_REG_PC,UC_ARM_REG_FPEXC,UC_ARM_REG_C1_C0_2)
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
from host import Host,ROOT,DEFAULT,SMOD_MENU,FIELDS
def fnv(a):
    x=2166136261
    for v in a: x=((x^v)*16777619)&0xffffffff
    return x
class Board:
    def __init__(self):
        data=(ROOT/'build/GRAIL.mod').read_bytes()
        magic,v,flags,name,size,digest,bss,on,off,unused=struct.unpack_from('<III32s6I',data)
        assert magic.to_bytes(4,'little')==b'SMOD' and v==2 and flags&32 and unused==0
        assert name.rstrip(b'\0')==b'Time Lapse Overdrive'
        code=data[68:68+size]
        self.code_bytes,self.reserved_bytes=size,bss
        assert fnv(code)==digest
        trailer=data[68+size:]
        tag,n,cfg,kind,changed=struct.unpack_from('<4sBBHI',trailer)
        assert tag==b'SMNU' and n==8 and cfg==kind==0
        assert len(trailer)==12+136*n+4 and fnv(trailer[:-4])==int.from_bytes(trailer[-4:],'little')
        for j,row in enumerate(SMOD_MENU):
            vals=struct.unpack_from('<BB2x24s'+'18s'*6,trailer,12+136*j)
            string=lambda k:k.split(b'\0')[0].decode()
            assert [string(vals[2]),vals[1],list(map(string,vals[3:3+vals[0]]))]==row
        with (ROOT/'build/grail.elf').open('rb') as f:
            elf=ELFFile(f)
            self.sym={sym.name[3:]:sym.entry.st_value for sym in elf.get_section_by_name('.symtab').iter_symbols() if sym.name.startswith('hg_')}
        assert (on,off,changed)==tuple(self.sym[k] for k in ['on','off','cfg_changed'])
        self.cpu=u=Uc(UC_ARCH_ARM,UC_MODE_THUMB)
        self.base=1<<20
        self.cfg=self.base+size
        self.stop=self.base+31*4096
        self.sp=self.stop-64
        u.mem_map(self.base,32*4096)
        u.mem_write(self.base,code)
        u.reg_write(UC_ARM_REG_C1_C0_2,u.reg_read(UC_ARM_REG_C1_C0_2)|(15<<20))
        u.reg_write(UC_ARM_REG_FPEXC,1<<30)
        self.state_bytes=self.call("state_bytes")
        assert self.state_bytes<=bss
        self.guard=self.cfg+bss
        u.mem_write(self.guard,b"end-of-state")
    def call(self,fn,*args):
        u=self.cpu
        for r,x in zip([UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3],args):u.reg_write(r,x)
        if len(args)>4:u.mem_write(self.sp,struct.pack('<'+'I'*(len(args)-4),*args[4:]))
        u.reg_write(UC_ARM_REG_LR,self.stop|1)
        u.reg_write(UC_ARM_REG_SP,self.sp)
        u.emu_start(self.base+self.sym[fn],self.stop,count=400000)
        assert u.reg_read(UC_ARM_REG_PC)==self.stop and u.reg_read(UC_ARM_REG_SP)==self.sp
        lo=u.reg_read(UC_ARM_REG_R0)
        if fn=='get':return struct.unpack('<d',struct.pack('<II',lo,u.reg_read(UC_ARM_REG_R1)))[0]
        return lo if lo<2**31 else lo-2**32
    def get(self,k):return self.call('get',FIELDS.index(k))
    def menu(self,options):self.cpu.mem_write(self.cfg,bytes(options))
    def check(self):assert self.cpu.mem_read(self.guard,12)==b'end-of-state'

def dense_meter_budget(board):
    board.menu([0,0,2,5,3,3,1,5])
    board.call('on',1)
    assert board.call('begin',18,0,12)==1
    board.cpu.mem_write(board.call('bins'),struct.pack('<256I',*[200+2*j for j in range(256)]))
    for _ in range(240):
        ticket=board.call('claim',*(int(board.get(k)) for k in ('due','si','ii','av')),1)
        assert board.call('meter',ticket)==1
    ticket=board.call('claim',*(int(board.get(k)) for k in ('due','si','ii','av')),1)
    instructions=0
    def count_instruction(*_):
        nonlocal instructions
        instructions+=1
    marker=b'\xa5'*4096
    board.cpu.mem_write(board.sp-len(marker),marker)
    hook=board.cpu.hook_add(UC_HOOK_CODE,count_instruction)
    board.cpu.ctl_flush_tb()
    try:
        assert board.call('meter',ticket)==1
    finally:
        board.cpu.hook_del(hook)
    stack=bytes(board.cpu.mem_read(board.sp-len(marker),len(marker)))
    touched=len(stack)-next(i for i,byte in enumerate(stack) if byte!=0xa5)
    assert board.get('history')==240 and 0<instructions<100_000 and 0<touched<512
    board.check()
    print(f"PASS dense 256-bin meter / 240-sample history: {instructions} ARM instructions, "
          f"{touched} stack bytes touched, {board.code_bytes} code bytes, "
          f"{board.reserved_bytes} bytes reserved")

def main():
    board=Board()
    native=Host()
    # The original presets and every added menu choice go through SMNU.
    # Compare the menu presets against explicit native controller settings.
    for mode,rising,profile in [(0,False,1),(1,True,1),(1,False,1),(0,True,1),
                                (2,False,2),(3,True,3),(4,False,3),(5,True,4)]:
        opts=DEFAULT.copy(); opts[0]=mode
        arm_options=opts[:7]+[SMOD_MENU[7][1]]
        arm_options[6]=profile
        board.menu(arm_options); board.call("on",1); assert board.get("phase")==1
        delay=[0,2,10][mode//2]
        assert board.get('due')==delay*1000
        frames=900 if mode<2 else 501
        opening=(45,15,12) if rising else (18,0,19 if profile==3 else 12)
        opts[0]=mode%2
        assert native.setup(*opts)==1
        assert native.ramp_params(profile-1,9,19 if mode==4 else 21)==1
        if mode>=2:
            assert board.call("frame_count",frames)==native.frame_count(frames)==1
        if mode==4:
            delay=3662
            assert board.call("start_delay",delay)==1
            # Cap at the opening f/9 even when the bright spike trips the guard.
            assert board.call("ramp_params",2,9,19)==1
        assert native.start_delay(delay)==1
        assert board.call("begin",*opening)==1
        assert native.begin(*opening)==1
        assert board.get("goal")==frames and board.get("due")==delay*1000
        if delay: assert board.call("claim",delay*1000-1,*opening,1)==0
        apertures=set()
        for j in range(frames):
            ss=native.snapshot()
            apertures.add(ss['av'])
            args=[int(ss[k]) for k in ("due","si","ii","av")]+[1]
            ticket=board.call('claim',*args)
            assert ticket==native.claim(*args)>0
            t=j/(frames-1)
            scene=(-3+14*t if rising else 11-14*t) + .1*math.sin(31*t)
            peak=min(248,max(5,round(103*2**((scene-ss["ev"])*.5))))
            h=[0]*256
            h[peak]=12000; h[max(0,peak-5)]+=2000
            h[255]=900 if 205<j<210 else 4
            native.submit(ticket,h)
            board.cpu.mem_write(board.call("bins"),struct.pack("<256I",*h))
            assert board.call("meter",ticket)==1
            for field in ("ramp","target","rate","guard","si","ii","av","due","interval","phase","count","trend"):
                a,b=board.get(field),native.val(field)
                assert abs(a-b)<1e-8,(mode,rising,j,field,a,b)
            board.check()
        assert board.get("phase")==4 and board.get("count")==frames
        assert (len(apertures)>1)==(profile>=3)
        if mode==4: assert (min(apertures),max(apertures))==(9,19)
        print("PASS ARM SMOD",("adaptive" if mode%2 else "fixed"),("sunrise" if rising else "sunset"),
              f"{frames} frames, ramp {profile-1}, {delay}s delay, host parity")
        board.call('off',0)
    arm_options=DEFAULT[:7]+[0]
    board.menu(arm_options);board.call('on',1)
    assert board.get('reserve')==1000 and board.get('shutter_cap_us')==1000000
    assert board.call('begin',40,0,12)==-3
    board.call('on',1);board.call('begin',18,0,12)
    stale=board.call('claim',0,18,0,12,1)
    board.call('off',0);board.call('on',1);board.call('begin',18,0,12)
    ticket=board.call('claim',0,18,0,12,1)
    assert ticket>stale and board.call('meter',stale)==0 and board.call('capture_failed',stale)==0
    assert board.call('hold_meter',ticket)==1 and board.get('skipped_meters')==1
    ticket=board.call('claim',5000,18,0,12,1)
    assert board.call('check_time',10501)==-11 and board.call('hold_meter',ticket)==0
    board.call('on',1);board.call('begin',18,0,12)
    board.menu([1]+arm_options[1:]);board.call('cfg_changed',2)
    assert board.get('error')==8
    board.call('off',0);assert board.get('phase')==0
    board.check()
    print(f"PASS SMOD checksum, 8 menu settings, shutter cap, lifecycle, stale captures and deadline; {board.state_bytes} state bytes")
    dense_meter_budget(board)
if __name__=="__main__":main()

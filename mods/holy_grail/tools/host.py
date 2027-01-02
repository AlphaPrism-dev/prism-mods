"""Typed wrapper for the C99 camera state machine. No hardware dependencies."""
import ctypes as c
from enum import IntEnum
from pathlib import Path
import json
ROOT=Path(__file__).resolve().parents[1]
OPTIONS=json.loads((ROOT/'menu.json').read_text())
MENU=OPTIONS[:8]
SHUTTER_OPTIONS=OPTIONS[8]
SMOD_MENU=OPTIONS[:7]+[SHUTTER_OPTIONS]
DEFAULT=[row[1] for row in MENU]
FIELDS=('phase error count goal si ii av due interval ramp ev target rate guard lum low high '
        'limited reserve history offset tolerance shutter_cap_us skipped_meters trend').split()
ERRORS=['OK','invalid menu','invalid camera settings','opening shutter too slow','clock error',
        'wrong capture ticket','invalid histogram','I/O failed','settings changed','readback mismatch',
        'overdue trigger','capture or processing deadline missed','metering unavailable for three frames']

class Phase(IntEnum):
    OFF, ARMED, READY, PENDING, DONE, FAULT = range(6)

class Host:
    def __init__(self):
        self.lib=c.CDLL(str(ROOT/'build/libgrail.so'))
        for name, count in dict(setup=8,shutter_limit=1,frame_count=1,start_delay=1,ramp_params=3,
                                begin=3,claim=5,check_time=1,meter=1,
                                hold_meter=1,capture_failed=1,iso=1,us=1,get=1,off=1,fail=0,
                                bins=0,cfg_changed=1,state_bytes=0).items():
            fn=getattr(self.lib,'hg_'+name)
            fn.argtypes=[c.c_int]*count
            fn.restype={'get':c.c_double,'bins':c.POINTER(c.c_uint32),'off':None,'cfg_changed':None}.get(name,c.c_int)
            setattr(self,name,fn)
        self.claim.argtypes[0]=c.c_uint32
        for name in ('check_time','meter','hold_meter','capture_failed'):
            getattr(self,name).argtypes=[c.c_uint32]
        self.observe=self.lib.hg_observe
        self.observe.argtypes=[c.c_uint32,c.c_double,c.c_double,c.c_double]
        self.observe.restype=c.c_int
    def val(self,name): return self.get(FIELDS.index(name))
    def snapshot(self):
        return {name:self.val(name) for name in FIELDS}
    def start(self,opts,si,ii,av,shutter_cap=SHUTTER_OPTIONS[1]):
        self.off(0)
        if self.setup(*opts)!=1 or self.shutter_limit(shutter_cap)!=1 or self.begin(si,ii,av)!=1:
            raise ValueError(self.error())
    def error(self):
        return ERRORS[int(self.val('error'))]
    def submit(self,ticket,bins):
        if len(bins)!=256 or any(not isinstance(v,int) or not 0<=v<=100_000_000 for v in bins):
            raise ValueError("expected 256 nonnegative histogram counts")
        data=(c.c_uint32*256)(*bins)
        c.memmove(self.bins(),data,c.sizeof(data))
        if self.meter(ticket)!=1: raise ValueError(self.error())

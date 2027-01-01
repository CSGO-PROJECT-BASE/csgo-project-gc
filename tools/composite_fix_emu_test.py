# Test for GC\composite_fix.cpp (added 4 Oct 2026).
# Runs the game's real skin texture loop (the bytes out of materialsystem.dll)
# in an emulator with the fix's patches and stubs applied, and checks that a
# good texture is still painted and a destroyed one is dropped without a crash.
#
# Needs: pip install unicorn keystone-engine
# Run:   python composite_fix_emu_test.py <path to composite_fix.cpp> <path to bin\materialsystem.dll>
import re,struct,sys
from unicorn import *; from unicorn.x86_const import *
from keystone import *
src=open(sys.argv[1]).read()
def asm_of(name):
    m=re.search(r'__declspec\(naked\) void '+name+r'\(\)\s*\{\s*__asm\s*\{(.*?)\n    \}\n\}',src,re.S); return m.group(1)
d=open(sys.argv[2],'rb').read()
IMG=0x10000000; text=d[0x400:0x400+0x91d46]
STUB=0x20000000; DATA=0x21000000; HOOK=0x22000000; STACK=0x30000000; HEAP=0x40000000
# hook addresses (python-implemented cdecl/thiscall functions: just 'ret')
H={n:HOOK+i*16 for i,n in enumerate(['CompositeFix_EntryLooksValid','CompositeFix_EntryStillValid','CompositeFix_Pass','CompositeFix_Wait','Sleep','Step','END_DROP','END_EXIT'])}
V={'s_resume':DATA,'s_drop':DATA+4,'s_exit':DATA+8,'s_step':DATA+12}
ks=Ks(KS_ARCH_X86,KS_MODE_32)
def assemble(name,addr):
    t=asm_of(name)
    for k,v in H.items(): t=t.replace(k,hex(v))
    for k,v in V.items(): t=t.replace('['+k+']','['+hex(v)+']')
    t=t.replace('0xC','0xc')
    enc,_=ks.asm(t,addr); return bytes(enc)
stubs={}
a=STUB
code=b''
for n in ['CompositeGuardStub','CompositePassStub','CompositeStepStub','CompositeWaitStub']:
    b=assemble(n,a); stubs[n]=a; code+=b.ljust(64,b'\xcc'); a+=64
M=0x40b55
def mkcall(patch,length,stub):
    return b'\xE8'+struct.pack('<i',stub-(patch+5))+b'\x90'*(length-5)
def run(scn):
    mu=Uc(UC_ARCH_X86,UC_MODE_32)
    mu.mem_map(IMG,0x100000); mu.mem_write(IMG+0x1000,text)
    mu.mem_map(STUB,0x1000); mu.mem_write(STUB,code)
    mu.mem_map(DATA,0x1000); mu.mem_map(HOOK,0x1000); mu.mem_write(HOOK,b'\xc3'*0x1000)
    mu.mem_map(STACK,0x10000); mu.mem_map(HEAP,0x10000)
    # patches, same bytes the C++ writes
    g=IMG+M+2
    mu.mem_write(g,b'\xE9'+struct.pack('<i',stubs['CompositeGuardStub']-(g+5))+b'\x90')
    mu.mem_write(IMG+M+11,mkcall(IMG+M+11,9,stubs['CompositePassStub']))
    mu.mem_write(IMG+M+24,mkcall(IMG+M+24,7,stubs['CompositeStepStub']))
    mu.mem_write(IMG+0x40b97,mkcall(IMG+0x40b97,18,stubs['CompositeWaitStub']))
    drop=IMG+0x40bbc; ext=IMG+0x40bd3
    mu.mem_write(DATA,struct.pack('<4I',IMG+M+10,drop,ext,H['Step']))
    # the drop path ends at 0x40bc3 ("carry on with the next entry"); stop there
    obj=HEAP+0x100; gen=HEAP+0x4000
    sp0=STACK+0x8000
    mu.reg_write(UC_X86_REG_ESP,sp0); mu.reg_write(UC_X86_REG_ESI,obj); mu.reg_write(UC_X86_REG_EBX,gen); mu.reg_write(UC_X86_REG_EDI,H['Sleep'])
    mu.reg_write(UC_X86_REG_EBP,0x11223344)
    log=[]; st={'pass':0,'wait':0,'stillvalid':0}
    def ret(v): mu.reg_write(UC_X86_REG_EAX,v)
    def hook(mu,addr,size,ud):
        if addr==H['CompositeFix_EntryLooksValid']: log.append('looks'); ret(scn['looks'])
        elif addr==H['CompositeFix_EntryStillValid']:
            v=scn['step_valid'][min(st['stillvalid'],len(scn['step_valid'])-1)]; st['stillvalid']+=1; log.append('still=%d'%v); ret(v)
        elif addr==H['CompositeFix_Pass']:
            v=scn['pass'][min(st['pass'],len(scn['pass'])-1)]; st['pass']+=1; log.append('pass=%d'%v); ret(v&0xffffffff)
        elif addr==H['CompositeFix_Wait']:
            v=scn['wait'][min(st['wait'],len(scn['wait'])-1)]; st['wait']+=1; log.append('wait=%d'%v); ret(0xABCDEF00|v)  # only al matters
        elif addr==H['Sleep']: log.append('sleep'); mu.reg_write(UC_X86_REG_ECX,0xdead); mu.reg_write(UC_X86_REG_EDX,0xbeef)
        elif addr==H['Step']:
            assert mu.reg_read(UC_X86_REG_ECX)==obj,'step this'; log.append('step'); mu.reg_write(UC_X86_REG_EAX,0x7777)
        elif addr==IMG+0x40bc3: log.append('NEXT'); mu.emu_stop()
        elif addr==ext: log.append('EXIT'); mu.emu_stop()
        elif addr==drop: log.append('drop')
    mu.hook_add(UC_HOOK_CODE,hook)
    def bad(mu,access,addr,size,value,ud): log.append('FAULT@%08X eip %08X'%(addr,mu.reg_read(UC_X86_REG_EIP))); return False
    mu.hook_add(UC_HOOK_MEM_UNMAPPED,bad)
    if scn.get('kill_after') is not None: pass
    try: mu.emu_start(IMG+M,0,count=20000)
    except UcError as e: log.append('UCERR %s eip %08X'%(e,mu.reg_read(UC_X86_REG_EIP)))
    ok_regs = mu.reg_read(UC_X86_REG_ESP)==sp0 and mu.reg_read(UC_X86_REG_ESI)==obj and mu.reg_read(UC_X86_REG_EBX)==gen and mu.reg_read(UC_X86_REG_EDI)==H['Sleep'] and mu.reg_read(UC_X86_REG_EBP)==0x11223344
    return log,ok_regs
tests=[
 ('good entry, three passes, no wait', dict(looks=1,pass_=0), dict(looks=1,**{'pass':[0,0,1]},step_valid=[1],wait=[0]), ['looks','pass=0','still=1','step','sleep','pass=0','still=1','step','sleep','pass=1','wait=0','NEXT']),
 ('bad at dequeue', None, dict(looks=0,**{'pass':[0]},step_valid=[1],wait=[0]), ['looks','drop','sleep','NEXT']),
 ('destroyed between passes (the crash)', None, dict(looks=1,**{'pass':[0,-1]},step_valid=[1],wait=[0]), ['looks','pass=0','still=1','step','sleep','pass=-1','drop','sleep','NEXT']),
 ('destroyed just before the work call', None, dict(looks=1,**{'pass':[0,-1]},step_valid=[0],wait=[0]), ['looks','pass=0','still=0','sleep','pass=-1','drop','sleep','NEXT']),
 ('wait loop twice then done', None, dict(looks=1,**{'pass':[1]},step_valid=[1],wait=[1,1,0]), ['looks','pass=1','wait=1','sleep','wait=1','sleep','wait=0','NEXT']),
]
allok=True
for name,_,scn,exp in tests:
    log,regs=run(scn); ok=(log==exp and regs); allok&=ok
    print('PASS' if ok else 'FAIL',name,'' if ok else (log,regs))
sys.exit(0 if allok else 1)

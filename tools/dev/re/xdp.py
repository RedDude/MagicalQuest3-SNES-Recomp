"""Direct-page + absolute + long references to low RAM. xdp.py ADDR... ; only plausible code banks 80-8F."""
import sys, dis65
R=dis65.ROM
for s in sys.argv[1:]:
    a=int(s,16); print('==',s)
    for i in range(0x0,min(len(R),0x100000)-3):
        if (i&0xffff)<0x8000: continue
        mn,md=dis65.T[R[i]]
        if md in('a','ax','ay') and R[i+1]|R[i+2]<<8==a: pass
        elif md=='al' and R[i+1]|R[i+2]<<8|R[i+3]<<16 in(a,0x7e0000|a): pass
        elif md in('d','dx') and a<0x100 and R[i+1]==a: pass
        else: continue
        print('%02X:%04X %s %s'%(0x80|i>>16,i&0xffff,mn,md))

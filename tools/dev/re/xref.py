"""Absolute-operand cross references. xref.py ADDR[-ADDR] ... (raw byte scan; false positives possible)"""
import sys, dis65
R=dis65.ROM
ops={o for o in range(256) if dis65.T[o][1] in('a','ax','ay')}
for spec in sys.argv[1:]:
    lo,_,hi=spec.partition('-'); lo=int(lo,16); hi=int(hi or spec.partition('-')[0],16)
    print('==',spec)
    for i in range(len(R)-2):
        if R[i] in ops and lo<=(R[i+1]|R[i+2]<<8)<=hi:
            print('%02X:%04X %s $%04X'%(0x80|i>>16 if (i&0xffff)>=0x8000 else 0xC0|i>>16,i&0xffff,dis65.T[R[i]][0]+{'a':'','ax':',X','ay':',Y'}[dis65.T[R[i]][1]],R[i+1]|R[i+2]<<8))

# exFAT: every cluster of every file marked in use, none in two files, none lost (tools/tests/fat/stress.c)
# SPDX-License-Identifier: MIT
import sys,struct
f=open(sys.argv[1],'rb'); base=int(sys.argv[2])
def rd(o,n): f.seek(base+o); return f.read(n)
b=rd(0,512); fo,fl,co,nc,root=struct.unpack_from('<IIIII',b,80); spc=1<<b[109]; cb=spc*512
fat=rd(fo*512,min(fl*512,4*(1<<20)))
nx=lambda c: struct.unpack_from('<I',fat,c*4)[0]
cl=lambda c: rd(co*512+(c-2)*cb,cb)
own={}; err=[]
def chain(first,size,contig,name):
    if first<2: 
        if size: err.append(('no cluster',name,size))
        return []
    n=(size+cb-1)//cb if size is not None else None
    if contig: L=list(range(first,min(first+n,first+200000)))
    else:
        L=[];c=first
        while 2<=c<0xfffffff7 and len(L)<200000 and (n is None or len(L)<=n): L.append(c); c=nx(c)
        if n is not None and len(L)!=max(n,0): err.append(('length',name,len(L),n))
    for c in L:
        if c in own: err.append(('CROSS',name,own[c],c))
        own[c]=name
    return L
bm=None
def walk(L,path):
    global bm
    d=b''.join(cl(c) for c in L); i=0
    while i<len(d) and d[i]:
        t=d[i]
        if t==0x81: a,l=struct.unpack_from('<IQ',d,i+20); bm=(a,l); chain(a,l,0,'bitmap')
        if t==0x82: a,l=struct.unpack_from('<IQ',d,i+20); chain(a,l,0,'upcase')
        if t==0x85:
            k=d[i+1]; at=struct.unpack_from('<H',d,i+4)[0]; st=d[i+32:i+64]; first,size=struct.unpack_from('<IQ',st,20)
            nm=b''.join(d[i+64+32*j+2:i+96+32*j] for j in range(k-1)).decode('utf-16le')[:st[3]]
            M=chain(first,size,st[1]&2,path+nm)
            if at&16: walk(M,path+nm+'/')
            i+=32*k
        i+=32
walk(chain(root,None,0,'root'),'/')
c=bm[0]; B=b''
while 2<=c<0xfffffff7: B+=cl(c); c=nx(c)
used={i*8+j+2 for i,x in enumerate(B[:bm[1]]) if x for j in range(8) if x>>j&1}
miss=set(own)-used; lost=used-set(own)
print('files clusters',len(own),'UNMARKED',len(miss),[own[c] for c in list(miss)[:4]],'lost',len(lost),'err',len(err),err[:4])
sys.exit(1 if miss or lost or err else 0)

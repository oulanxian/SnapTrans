#!/usr/bin/env python3
"""Generate app.ico / app.icns from PNG files using only the stdlib."""
import struct, sys, os
def ico(pngs, out):
    entries=[]; offset=6+16*len(pngs); blobs=[]
    for size,path in pngs:
        data=open(path,'rb').read(); blobs.append(data)
        entries.append(struct.pack('<BBBBHHII', size%256, size%256, 0, 0, 1, 32, len(data), offset))
        offset+=len(data)
    with open(out,'wb') as f:
        f.write(struct.pack('<HHH',0,1,len(pngs)))
        for e in entries: f.write(e)
        for b in blobs: f.write(b)
def icns(pngs, out):
    types={16:b'icp4',32:b'icp5',64:b'icp6',128:b'ic07',256:b'ic08',512:b'ic09',1024:b'ic10'}
    chunks=b''
    for size,path in pngs:
        if size not in types: continue
        data=open(path,'rb').read()
        chunks+=types[size]+struct.pack('>I',len(data)+8)+data
    with open(out,'wb') as f:
        f.write(b'icns'+struct.pack('>I',len(chunks)+8)+chunks)
if __name__=='__main__':
    mode, out = sys.argv[1], sys.argv[2]
    pngs=[]
    for a in sys.argv[3:]:
        size=int(os.path.basename(a).split('-')[1].split('.')[0]); pngs.append((size,a))
    (ico if mode=='ico' else icns)(sorted(pngs), out)

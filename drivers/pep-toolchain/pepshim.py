import os,re,sys
repo='/run/media/asus/Work/PadProGT/work/woa-drivers/upstream-ref/QualcommPEP'
W='/run/media/asus/Work/PadProGT/work/woa-drivers/wdk-26100/c/Include'
dirs=[repo+'/Framework/PEP/inc',repo+'/Framework/PEP/8845/inc',repo+'/Framework/DeviceLib/inc',
      repo+'/SystemLibs/GLINK/inc',repo+'/SystemLibs/SCMI/inc',repo+'/SystemLibs/SCMI/8845/inc',
      repo+'/SystemLibs/ARC/inc',repo+'/SystemLibs/CmdDb/inc',repo+'/SystemLibs/DAL/inc',
      repo+'/SystemLibs/ICB/8845/inc',repo+'/SystemLibs/NPA/inc',repo+'/SystemLibs/PPP/8845/inc',
      repo+'/SystemLibs/RPMh/8845/inc',repo+'/SystemLibs/TLMM/8845/inc',repo+'/SystemLibs/Tsens/inc',
      repo+'/SystemLibs/clock/8845/inc',repo+'/api',
      W+'/10.0.26100.0/km',W+'/10.0.26100.0/km/crt',W+'/10.0.26100.0/shared',W+'/10.0.26100.0/ucrt',
      W+'/wdf/kmdf/1.33',W+'/wdf/kmdf/1.33/um']
files={}
for d in dirs:
    for root,_,fs in os.walk(d):
        for f in fs:
            p=os.path.join(root,f)
            files.setdefault(f.lower(),p)
names=set()
pat=re.compile(r'#\s*include\s*[<"]([^>"]+)[>"]')
for root,_,fs in os.walk(repo):
    for f in fs:
        if f.lower().endswith(('.c','.h','.cpp')):
            try: t=open(os.path.join(root,f),errors='ignore').read()
            except: continue
            for n in pat.findall(t):
                if '/' not in n and '\\' not in n: names.add(n)
for d in [W+'/10.0.26100.0/km',W+'/10.0.26100.0/km/crt',W+'/10.0.26100.0/shared',W+'/10.0.26100.0/ucrt',W+'/wdf/kmdf/1.33']:
    for root,_,fs in os.walk(d):
        for f in fs:
            try: t=open(os.path.join(root,f),errors='ignore').read()
            except: continue
            for n in pat.findall(t):
                if '/' not in n and '\\' not in n: names.add(n)
os.makedirs('/tmp/pepshim',exist_ok=True)
made=0;miss=[]
for n in sorted(names):
    src=files.get(n.lower())
    if not src: miss.append(n); continue
    dst='/tmp/pepshim/'+n
    if not os.path.lexists(dst):
        os.symlink(src,dst); made+=1
print('shims',made,'missing',len(miss)); print('missing sample',miss[:15])

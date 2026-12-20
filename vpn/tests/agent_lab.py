"""Local test. No Docker networking. Each agent has a separate Linux TUN."""
import time, sys, concurrent.futures, json, os, pathlib, secrets, selectors, subprocess as sp, tempfile
from contextlib import ExitStack
root=pathlib.Path(__file__).resolve().parents[1]
account=root.parents[1]/'account-page'
sdk=root.parents[1]/'fortisauth/include'
image=os.environ.get('FW_AGENT_IMAGE','fw-adaptive-builder')
run=['docker','run','--rm','--pull=never','--network','none']
def send(p,text):
    p.stdin.write(text+'\n')
    p.stdin.flush()
def line(p,timeout=15):
    with selectors.DefaultSelector() as sel:
        sel.register(p.stdout,selectors.EVENT_READ)
        assert sel.select(timeout),'timed out'
    value=p.stdout.readline().strip()
    assert value,'process exited'
    return value
def stop(p):
    p.terminate()
    try:p.wait(3)
    except sp.TimeoutExpired:p.kill();p.wait()
def execute(out,number):
    with ExitStack() as stack:
        def start(args,**opts):
            proc=sp.Popen(args,stdin=sp.PIPE,stdout=sp.PIPE,text=True,**opts)
            stack.callback(stop,proc)
            return proc
        tmp=pathlib.Path(stack.enter_context(tempfile.TemporaryDirectory()))
        for directory in ([tmp,tmp/'standby'] if number in (4,5) or number>=9 else [tmp]):
            directory.mkdir(exist_ok=True)
            sp.run(['sh',root/'tests/credentials.sh'],cwd=directory,check=True,stderr=sp.DEVNULL)
            with (directory/'fixture').open('w') as target:
                sp.run(['node_modules/.bin/tsx','tools/admission-fixture.ts',directory/'client.pem','--dual'],cwd=account,stdout=target,check=True)
        if number>=12:
            import shutil
            provider=start(['node_modules/.bin/tsx','tools/agent-product-fixture.ts',str(tmp),'short' if number>12 else 'normal'],cwd=account)
            pin,digest,initial=line(provider).split()
            for file in ['client.key','client.pem','ca.pem','server.key','server.pem']:
                shutil.copyfile(tmp/file,tmp/'standby'/file)
            for path in [tmp,tmp/'standby']:
                (path/'fixture').write_text('x\nx\n'+pin+'\nx\n'+digest+'\n'+initial+'\n')
        (tmp/'resolv.conf').write_text('nameserver 1.1.1.1\n')
        if broker:
            issuer,identity=input().split()
        else:
            signer=start(['node','--import','tsx','--input-type=module','-e',"""
              import {serviceToken} from './src/service-token.ts';
              import {generateKeyPairSync} from 'node:crypto';
              import {createInterface} from 'node:readline';
              const {publicKey,privateKey}=generateKeyPairSync('ed25519');
              console.log(publicKey.export({type:'spki',format:'der'}).subarray(-32).toString('hex'));
              for await(const data of createInterface({input:process.stdin})){
                // Allow for a sub-second Docker VM lag in the synthetic issuer only.
                const now=Math.floor(Date.now()/1000);
                const lease=data.includes(" vpn.connect ");
                console.log(serviceToken(privateKey,lease?(data.split(" ").length===5?"agent.v3":"agent.v2"):"agent.v1","vpn-control",now-1,now+Number(process.argv[1]),data+(lease?" 100000 "+process.argv[2]:"")));
              }
            ""","55" if number>=9 else "6" if number in (1,6,7,8) else "30","2000000" if number>=9 else "1536" if number==2 else "50000"],cwd=account)
            issuer=line(signer)
            identity=secrets.token_hex(32)
        volume='fw-agent-'+secrets.token_hex(8)
        sp.run(['docker','volume','create',volume],stdout=sp.DEVNULL,check=True)
        stack.callback(sp.run,['docker','volume','rm',volume],stdout=sp.DEVNULL)
        def container(role,flags,args):
            name=volume+role
            stack.callback(sp.run,['docker','rm','-f',name],stdout=sp.DEVNULL,stderr=sp.DEVNULL)
            return start(run+['-i','--name',name,'--cap-drop','ALL','--security-opt','no-new-privileges',
              '-e','FORTISWIRE_AGENT_DNS=1.1.1.1','-v',volume+':/bus','-v',str(root/'tests/agent_netns.py')+':/lab.py:ro',*flags,'--entrypoint','python3',image,'/lab.py',role,*args])
        ctl=container('control',['-v',str(root/'tests/agent_link.py')+':/link.py:ro','-v',str(out)+':/out:ro','-v',str(tmp)+':/keys:ro','-w','/keys'],[issuer,identity,str(number)])
        assert line(ctl)=='waiting'
        app=container('workload',['-v',str(tmp/'resolv.conf')+':/etc/resolv.conf:ro','-v',str(out)+':/out:ro','--device','/dev/net/tun','--cap-add','NET_ADMIN','--cap-add','SETUID','--cap-add','SETGID'],[])
        if number in (6,7,8,9,10,11,12):
            assert line(ctl)=='signer'
            relay=start(['docker','exec','-i',volume+'control','python3','/lab.py','relay'])
        if number>=12:
            assert line(ctl)=='products'
            products=start(['docker','exec','-i',volume+'control','python3','/lab.py','relay','/tmp/products'])
        def command(op):
            if op!='vpn.connect':send(ctl,op)
            nonce=line(ctl)
            if broker:
                print(op,nonce,flush=True)
                send(ctl,input())
            else:
                send(signer,' '.join([identity,op,'GB',nonce]))
                send(ctl,line(signer))
            return json.loads(line(ctl))
        if number==3:
            nonce=line(ctl)
            send(signer,' '.join([identity,'vpn.connect','PL',nonce]))
            send(ctl,line(signer))
            assert ctl.wait(5)==1
            send(app,'blocked')
            assert line(app)=='blocked'
            print('wrong-country lease rejected, workload blocked',file=sys.stderr)
            return
        initial=command('vpn.connect')
        assert initial['state']=='connected'
        if number>12:
            old=line(products,20)
            if number!=16:
                send(provider,old)
                token,cert=line(provider).split()
                if number==13:
                    prefix,signature=token.rsplit('.',1)
                    token=prefix+'.'+('A' if signature[0]!='A' else 'B')+signature[1:]
                elif number==14:
                    import base64
                    wrong=sp.check_output(['openssl','x509','-in',tmp/'outsider.pem','-outform','DER'])
                    cert=base64.urlsafe_b64encode(wrong).decode().rstrip('=')
                else:token=initial
                send(products,token+' '+cert)
            time.sleep(.25)
            state=command('vpn.status')
            assert state['productGeneration']==1 and state['rotations']==0
            assert ctl.wait(12)==1
            send(app,'blocked')
            assert line(app)=='blocked'
            print(['forged JWT','mismatched certificate','replay','missing broker'][number-13],'failed closed',flush=True)
            return
        def inject(which,fault):
            # The namespaces share a Linux monotonic clock. Include the
            # time between fault injection and the workload's first probe.
            return float(sp.check_output(['docker','exec',volume+'control','python3','-c',
              f"import time,os,signal;pid=int(open('/tmp/{which}').read());print(time.monotonic());os.kill(pid,signal.{fault})"]))
        if number>=9:
            cutover=number==12 and os.getenv('FW_AGENT_CUTOVER')=='1'
            print('startup',number,initial,flush=True)
            interrupted=False
            retry_once=number==12 and os.getenv("FW_AGENT_RETRY")=="1"
            seconds=int(os.environ.get('FW_SOAK_SECONDS','300'))
            send(app,'soak '+str(seconds))
            end=time.monotonic()+seconds
            while time.monotonic()<end:
                with selectors.DefaultSelector() as sel:
                    sel.register(relay.stdout,selectors.EVENT_READ)
                    if number==12:sel.register(products.stdout,selectors.EVENT_READ)
                    events=sel.select(max(0,end-time.monotonic()))
                    if not events:break
                    if number==12 and events[0][0].fileobj is products.stdout:
                        parent=line(products)
                        if retry_once:
                            send(products,'retry')
                            assert line(products,6)==parent
                            retry_once=False
                            print('same parent retried',flush=True)
                        send(provider,parent)
                        reply=line(provider)
                        if cutover and not interrupted:
                            inject('primary','SIGSTOP')
                            try:
                                send(products,reply)
                                time.sleep(2)
                            finally:
                                inject('primary','SIGCONT')
                            interrupted=True
                        else:
                            send(products,reply)
                        continue
                prior,fresh=line(relay).split()
                send(signer,' '.join([identity,'vpn.connect','GB',fresh,prior]))
                send(relay,line(signer))
            result=json.loads(line(app,5))
            status=command('vpn.status')
            print('profile',number,seconds,result,status,flush=True)
            assert result['received']>.75*result['sent'] and result['max_gap_ms']<2000
            assert status['switches']==initial['switches']+int(cutover)
            if number==12:
                assert not retry_once
                assert status['productGeneration']>=1+seconds//25
                assert status['rotations']>=2*(status['productGeneration']-2)
            assert status['renewals']>=seconds//56 and status['rotations']>=2*(seconds//225)
            assert command('vpn.disconnect')['state']=='disconnected'
            assert ctl.wait(5)==0
            return
        send(app,'echo')
        assert line(app)=='echo'
        status=command('vpn.status')
        quota=30000 if broker else (1536 if number==2 else 50000)
        assert status['up']==128 and status['down']==128 and status['remaining']==quota-256,status
        if number==2:
            for _ in range(5):
                send(app,'echo')
                assert line(app)=='echo'
        if number in (4,5):
            def wait_standby():
                for _ in range(35):
                    if command('vpn.status')['standby']:return
                    time.sleep(.1)
                raise AssertionError("standby unavailable")
            wait_standby()
            send(app,'dns')
            assert line(app)=='dns'
            send(app,'alternate')
            assert line(app)=='blocked'
            sig='SIGSTOP' if number==4 else 'SIGKILL'
            injected=inject('primary',sig)
            send(app,'probe')
            elapsed=float(line(app))-injected
            assert 0<elapsed<2,elapsed
            assert command('vpn.status')['switches']==1
            send(app,'dns')
            assert line(app)=='dns'
            if number==4:
                inject('primary','SIGCONT')
            else:
                restart=start(['docker','exec','-i',volume+'control','python3','/lab.py','restart'])
                assert int(line(restart))>0
            wait_standby()
            injected=inject('secondary','SIGSTOP')
            send(app,'probe')
            reverse=float(line(app))-injected
            assert 0<reverse<2 and command('vpn.status')['switches']==2
            send(app,'dns')
            assert line(app)=='dns'
            print('return first reply',round(reverse*1000),'ms, DNS passed',file=sys.stderr)
            print(sig,'first reply' ,round(elapsed*1000),'ms, DNS passed',file=sys.stderr)
        if number in (6,7):
            prior,fresh=line(relay,65).split()
            if broker:
                print('renew',fresh,prior,flush=True)
                send(relay,input())
            else:
                send(signer,' '.join([identity,'vpn.connect','GB',fresh,prior if number==6 else secrets.token_hex(32)]))
                send(relay,line(signer))
            if number==6:
                time.sleep(10.4 if broker else 2.25)
                assert command('vpn.status')['renewals']==1
                send(app,'echo')
                assert line(app)=='echo'
        if number in (1,2,7,8):
            assert json.loads(line(ctl))['state']=='disconnected'
        else:
            assert command('vpn.disconnect')['state']=='disconnected'
        assert ctl.wait(5)==0
        send(app,'blocked')
        assert line(app)=='blocked'
        print('agent',number,'authenticated encrypted echo, counters and', ['disconnect','expiry','quota exhaustion','country','silent loss','hard loss','renewal','wrong predecessor','unresponsive signer'][number], 'passed',file=sys.stderr)
broker=sys.argv[1:] in (['--broker'],['--broker-renew'])
with tempfile.TemporaryDirectory() as build:
    flags=['-e','CXXFLAGS=-O1 -g0 -std=c++23 -pthread -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all'] if os.environ.get('FW_AGENT_SANITIZE')=='1' else []
    if os.environ.get('FW_AGENT_AEGIS'):
        flags+=['-v',str(pathlib.Path(os.environ['FW_AGENT_AEGIS']).resolve())+':/aegis:ro','-e','AEGIS_DIR=/aegis','-e','AGENT_LOOPBACK=1']
    sp.run(run+flags+['--entrypoint','sh','-v',str(sdk)+':/sdk:ro','-v',str(root)+':/src:ro','-w','/src','-v',build+':/out',image,'-c',
      'make -j3 AGENT_SDK=/sdk OUT=/out agent /out/agent_gateway /out/agent_meter && /out/agent_meter'],stdout=sys.stderr,check=True)
    if broker:
        execute(build,6 if sys.argv[1]=="--broker-renew" else 0)
        sys.exit(0)
    if sys.argv[1:]==['--deny']:
        with concurrent.futures.ThreadPoolExecutor(4) as pool:
            list(pool.map(lambda i:execute(build,i),range(13,17)))
        sys.exit(0)
    if sys.argv[1:]==['--products']:
        execute(build,12)
        sys.exit(0)
    if sys.argv[1:]==['--soak']:
        with concurrent.futures.ThreadPoolExecutor(3) as pool:
            list(pool.map(lambda i:execute(build,i),[9,10,11]))
        sys.exit(0)
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        list(pool.map(lambda i:execute(build,i),range(9)))

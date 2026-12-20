"""Local test. No Docker networking. Each agent has a separate Linux TUN."""
import sys, concurrent.futures, json, os, pathlib, secrets, selectors, subprocess as sp, tempfile
from contextlib import ExitStack
root=pathlib.Path(__file__).resolve().parents[1]
account=root.parents[1]/'account-page'
sdk=root.parents[1]/'fortisauth/include'
image=os.environ.get('FW_AGENT_IMAGE','fw-adaptive-builder')
run=['docker','run','--rm','--pull=never','--network','none']
def send(p,text):
    p.stdin.write(text+'\n')
    p.stdin.flush()
def line(p):
    with selectors.DefaultSelector() as sel:
        sel.register(p.stdout,selectors.EVENT_READ)
        assert sel.select(15),'timed out'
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
        sp.run(['sh',root/'tests/credentials.sh'],cwd=tmp,check=True,stderr=sp.DEVNULL)
        with (tmp/'fixture').open('w') as target:
            sp.run(['node_modules/.bin/tsx','tools/admission-fixture.ts',tmp/'client.pem','--dual'],cwd=account,stdout=target,check=True)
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
                const now=Math.floor(Date.now()/1000);
                const lease=data.includes(" vpn.connect ");
                console.log(serviceToken(privateKey,lease?"agent.v2":"agent.v1","vpn-control",now,now+Number(process.argv[1]),data+(lease?" 100000 "+process.argv[2]:"")));
              }
            ""","6" if number==1 else "30","1536" if number==2 else "50000"],cwd=account)
            issuer=line(signer)
            identity=secrets.token_hex(32)
        volume='fw-agent-'+secrets.token_hex(8)
        sp.run(['docker','volume','create',volume],stdout=sp.DEVNULL,check=True)
        stack.callback(sp.run,['docker','volume','rm',volume],stdout=sp.DEVNULL)
        def container(role,flags,args):
            name=volume+role
            stack.callback(sp.run,['docker','rm','-f',name],stdout=sp.DEVNULL,stderr=sp.DEVNULL)
            return start(run+['-i','--name',name,'--cap-drop','ALL','--security-opt','no-new-privileges',
              '-v',volume+':/bus','-v',str(root/'tests/agent_netns.py')+':/lab.py:ro',*flags,'--entrypoint','python3',image,'/lab.py',role,*args])
        ctl=container('control',['-v',str(out)+':/out:ro','-v',str(tmp)+':/keys:ro','-w','/keys'],[issuer,identity])
        assert line(ctl)=='waiting'
        app=container('workload',['-v',str(out)+':/out:ro','--device','/dev/net/tun','--cap-add','NET_ADMIN','--cap-add','SETUID','--cap-add','SETGID'],[])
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
        assert command('vpn.connect')['state']=='connected'
        send(app,'echo')
        assert line(app)=='echo'
        status=command('vpn.status')
        quota=30000 if broker else (1536 if number==2 else 50000)
        assert status['up']==128 and status['down']==128 and status['remaining']==quota-256,status
        if number==2:
            for _ in range(5):
                send(app,'echo')
                assert line(app)=='echo'
        if number:
            assert json.loads(line(ctl))['state']=='disconnected'
        else:
            assert command('vpn.disconnect')['state']=='disconnected'
        assert ctl.wait(5)==0
        send(app,'blocked')
        assert line(app)=='blocked'
        print('agent',number,'authenticated encrypted echo, counters and', ['disconnect','expiry','quota exhaustion'][number], 'passed',file=sys.stderr)
broker=sys.argv[1:]==['--broker']
with tempfile.TemporaryDirectory() as build:
    sp.run(run+['--entrypoint','sh','-v',str(sdk)+':/sdk:ro','-v',str(root)+':/src:ro','-w','/src','-v',build+':/out',image,'-c',
      'make -j3 AGENT_SDK=/sdk OUT=/out agent /out/agent_gateway /out/agent_meter && /out/agent_meter'],stdout=sys.stderr,check=True)
    if broker:
        execute(build,0)
        sys.exit(0)
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        list(pool.map(lambda i:execute(build,i),range(4)))

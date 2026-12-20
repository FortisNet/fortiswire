"""Offline Linux qualification only. Run inside the two networkless containers."""
import time, fcntl, os, socket, struct, subprocess, sys

def isolated():
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as control:
        for _,name in socket.if_nameindex():
            flags=fcntl.ioctl(control,0x8913,struct.pack('16s24x',name.encode()))
            if name!='lo' and struct.unpack_from('H',flags,16)[0]&1:
                return False
    return len(open('/proc/net/route').read().splitlines())==1

def workload():
    assert isolated()
    os.execv('/out/fortiswire-isolate',['fortiswire-isolate','192.0.2.1',sys.executable,'/lab.py','echo'])

def echo():
    assert os.getuid()==os.getgid()==65534 and not os.getgroups()
    status=dict(line.split(':',1) for line in open('/proc/self/status'))
    assert not int(status['CapEff'],16) and int(status['NoNewPrivs'])==1
    assert all(row.startswith('fwagent0') for row in open('/proc/net/route').read().splitlines()[1:])
    with socket.socket(socket.AF_INET6,socket.SOCK_DGRAM) as ipv6:
        try:
            ipv6.sendto(b"probe",("2001:db8::1",40001))
        except OSError:
            pass
        else:
            raise AssertionError("unexpected IPv6 route")
    udp=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
    udp.settimeout(2)
    for cmd in sys.stdin:
        if cmd.strip()=='dns':
            assert socket.gethostbyname('agent.test.')=='203.0.113.42'
            print('dns',flush=True)
            continue
        if cmd.strip()=='alternate':
            udp.settimeout(.25)
            udp.sendto(os.urandom(32),('8.8.8.8',53))
            try: udp.recv(512)
            except socket.timeout: pass
            else: raise AssertionError("unmanaged DNS")
            udp.settimeout(2)
            print('blocked',flush=True)
            continue
        if cmd.strip()=='probe':
            start=time.monotonic()
            udp.settimeout(.025)
            while time.monotonic()-start<3:
                data=os.urandom(100)
                udp.sendto(data,('1.1.1.1',40001))
                try:
                    if udp.recv(512)==data:break
                except socket.timeout:pass
            else:raise AssertionError("failover timeout")
            udp.settimeout(2)
            print(time.monotonic(),flush=True)
            continue
        payload=os.urandom(100)
        try:
            udp.sendto(payload,('1.1.1.1',40001))
            received=udp.recv(512)
        except OSError:
            assert cmd.strip()=='blocked'
            print('blocked',flush=True)
        else:
            assert received==payload and cmd.strip()=='echo'
            print('echo',flush=True)

def controller():
    listen=socket.socket(socket.AF_UNIX)
    listen.bind('/bus/tun')
    listen.listen()
    print('waiting',flush=True)
    conn,_=listen.accept()
    _,anc,_,_=conn.recvmsg(1,socket.CMSG_SPACE(4))
    tun=struct.unpack('i',anc[0][2])[0]
    assert isolated()
    conn.close()
    listen.close()
    os.unlink('/bus/tun')
    case=int(sys.argv[4])
    args=['fortiswire-agent',sys.argv[2],sys.argv[3],'GB']
    tickets=[]
    for directory in (['.','standby'] if case in (4,5) else ['.']):
        rows=open(directory+'/fixture').read().splitlines()
        gateway=subprocess.Popen(['/out/agent_gateway'],cwd=directory,stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True)
        gateway.stdin.write(rows[2]+'\n')
        gateway.stdin.close()
        port=int(gateway.stdout.readline())
        args+=['127.0.0.1',str(port)]
        if directory=='.':
            args+=['1']
            open('/tmp/port','w').write(str(port))
            open('/tmp/primary','w').write(str(gateway.pid))
        else:
            open('/tmp/secondary','w').write(str(gateway.pid))
        tickets.append(rows[5])
    if case in (6,7,8):
        signer=socket.socket(socket.AF_UNIX)
        signer.bind('/tmp/signer')
        signer.listen()
        print('signer',flush=True)
        session,_=signer.accept()
        signing=fcntl.fcntl(session,fcntl.F_DUPFD_CLOEXEC,20)
        args+=['--renew']
    r,w=os.pipe()
    os.write(w,('\n'.join(tickets)+'\n').encode())
    os.close(w)
    r=fcntl.fcntl(r,fcntl.F_DUPFD_CLOEXEC,10)
    os.dup2(tun,3,inheritable=True)
    os.dup2(r,4,inheritable=True)
    if case in (6,7,8):os.dup2(signing,5,inheritable=True)
    os.execv('/out/fortiswire-agent',args)

def relay():
    sock=socket.socket(socket.AF_UNIX)
    sock.connect('/tmp/signer')
    for request in sock.makefile():
        print(request.strip(),flush=True)
        sock.sendall((input()+'\n').encode())

if sys.argv[1]=='workload':
    workload()
elif sys.argv[1]=='echo':
    echo()
elif sys.argv[1]=='restart':
    os.environ['TEST_REBIND']=open('/tmp/port').read()
    r,w=os.pipe()
    os.write(w,(open('fixture').read().splitlines()[2]+'\n').encode())
    os.close(w)
    os.dup2(r,0)
    os.execv('/out/agent_gateway',['agent_gateway'])
elif sys.argv[1]=='relay':
    relay()
else:
    controller()

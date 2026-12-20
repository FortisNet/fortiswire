"""Seeded loopback impairment on encrypted datagrams, including handshakes."""
import heapq, random, selectors, socket, subprocess, sys, time

profile=int(sys.argv[1])
loss,low,high={9:(0,0,0),10:(.02,10,80),11:(.05,40,250),12:(.01,5,35)}[profile]
rng=random.Random(7400+profile+int(sys.argv[2]))
loop=selectors.DefaultSelector()
front=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
front.bind(('127.0.0.1',0))
print(front.getsockname()[1],flush=True)
loop.register(front,selectors.EVENT_READ)
peers={}
pending=[]
seq=0
key=open('fixture').read().splitlines()[2]
while True:
    now=time.monotonic()
    while pending and pending[0][0]<=now:
        _,_,sock,addr,packet=heapq.heappop(pending)
        sock.sendto(packet,addr)
    timeout=max(0,pending[0][0]-now) if pending else .5
    for event,_ in loop.select(timeout):
        packet,src=event.fileobj.recvfrom(65535)
        if rng.random()<loss:continue
        if event.fileobj is front:
            if src not in peers:
                assert len(peers)<32
                gateway=subprocess.Popen(['/out/agent_gateway'],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True)
                gateway.stdin.write(key+'\n')
                gateway.stdin.close()
                port=int(gateway.stdout.readline())
                backend=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
                backend.bind(('127.0.0.1',0))
                loop.register(backend,selectors.EVENT_READ,src)
                peers[src]=(backend,('127.0.0.1',port),gateway)
            sock,addr,_=peers[src]
        else:
            sock,addr=front,event.data
        seq+=1
        heapq.heappush(pending,(time.monotonic()+rng.uniform(low,high)/1000,seq,sock,addr,packet))

"""Disposable localhost interoperability probes. No FortisNet identities or gateway traffic."""
import asyncio, os, ssl, subprocess, tempfile, pathlib, socket, time
from noise.connection import NoiseConnection, Keypair
from aioquic.asyncio import connect, serve, QuicConnectionProtocol
from aioquic.quic.configuration import QuicConfiguration
from aioquic.quic.events import DatagramFrameReceived

def noise():
    # Use library-managed keys and handshake. This fixture intentionally
    # tests a channel only. It has no certificate authorization integration.
    a, b = [NoiseConnection.from_name(b'Noise_XX_25519_ChaChaPoly_SHA256') for _ in range(2)]
    a.set_as_initiator()
    b.set_as_responder()
    for side in a,b:
        side.set_keypair_from_private_bytes(Keypair.STATIC, os.urandom(32))
        side.start_handshake()
    for sender, receiver in [(a,b),(b,a),(a,b)]:
        receiver.read_message(sender.write_message())
    assert a.handshake_finished and b.handshake_finished
    assert b.decrypt(a.encrypt(b'first')) == b'first'
    assert a.decrypt(b.encrypt(b'reply')) == b'reply'
    print('Noise XX library handshake and ordered round trip passed')

class Echo(QuicConnectionProtocol):
    def quic_event_received(self,event):
        if isinstance(event, DatagramFrameReceived):
            self._quic.send_datagram_frame(event.data)
            self.transmit()
        else:
            super().quic_event_received(event)

class Receiver(QuicConnectionProtocol):
    def __init__(self,*args,**kwargs):
        super().__init__(*args,**kwargs)
        self.messages = asyncio.Queue()
    def quic_event_received(self,event):
        if isinstance(event,DatagramFrameReceived):
            self.messages.put_nowait(event.data)
        else:
            super().quic_event_received(event)

async def quic(port, tmp):
    cert,key = tmp+'/server.pem',tmp+'/server.key'
    subprocess.run(['openssl','req','-new','-x509','-newkey','ec','-pkeyopt','ec_paramgen_curve:P-256',
                    '-nodes','-subj','/CN=localhost','-addext','subjectAltName=DNS:localhost','-days','1',
                    '-out',cert,'-keyout',key],check=True,stderr=subprocess.DEVNULL)
    server=QuicConfiguration(is_client=False,max_datagram_frame_size=65536)
    server.load_cert_chain(cert,key)
    client=QuicConfiguration(is_client=True,server_name='localhost',cafile=cert,
                             verify_mode=ssl.CERT_REQUIRED,max_datagram_frame_size=65536)
    listener=await serve('127.0.0.1',port,configuration=server,create_protocol=Echo)
    try:
        async with connect('127.0.0.1',port,configuration=client,create_protocol=Receiver) as conn:
            for i in range(100):
                data=i.to_bytes(4,'big')+bytes(996)
                conn._quic.send_datagram_frame(data)
                conn.transmit()
                assert await asyncio.wait_for(conn.messages.get(),2)==data
                if i==49: conn.request_key_update()
        print('QUIC 100 datagrams with mid-run key update request passed')
    finally:
        listener.close()

def wolf(port,root):
    args=['-u','-v','4','-p',str(port)]
    with subprocess.Popen(['examples/server/server',*args],cwd=root,stdout=subprocess.PIPE) as server:
        try:
            time.sleep(.25)
            result=subprocess.run(['examples/client/client',*args],cwd=root,timeout=8,
                                  stdout=subprocess.PIPE,check=True)
            response=server.communicate(timeout=8)[0]
            assert b'DTLSv1.3' in result.stdout and b'DTLSv1.3' in response and b'Client message:' in response
            print('wolfSSL DTLS 1.3 mutual certificate examples passed')
        finally:
            if server.poll() is None: server.kill()

if __name__=='__main__':
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
        s.bind(('127.0.0.1',0))
        port=s.getsockname()[1]
    noise()
    with tempfile.TemporaryDirectory() as directory:
        asyncio.run(asyncio.wait_for(quic(port,directory),12))
    wolf(port,pathlib.Path('build/321/wolf'))

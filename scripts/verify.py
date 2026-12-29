"""Run only against the project's isolated test database. Creates random users and verifies attendance records."""
import concurrent.futures as cf
import os, secrets, socket, struct, subprocess, time
from pathlib import Path

# Fault injection below is only safe in verify-vm.sh's temporary database.
if (not __debug__ or os.environ.get('FACE_TEST_ROOT')!=str(Path.cwd()) or
        not Path.cwd().name.startswith('face-test-') or
        os.environ.get('FACE_SOCKET')!=str(Path.cwd()/'.state/mysql.sock') or
        not (Path.cwd()/'.state/first-pass').is_file()):
    raise SystemExit('Run bash scripts/verify-vm.sh in the project root')
port = 19093
os.environ['FACE_PORT'] = str(port)
addr = ('127.0.0.1',port)
pw = secrets.token_hex(12)
tag = secrets.token_hex(4)
alice, bob, root = ('a'+tag, 'b'+tag, 'r'+tag)
A, B = 'samples/a.jpg','samples/b.jpg'
def client(*args, ok=True, password=pw):
    p = subprocess.run(['build/face_client',*args], input=password+'\n',
                       text=True, capture_output=True, timeout=90)
    result=(p.stdout+p.stderr).strip()
    assert (p.returncode==0)==ok,(args,result)
    return result
def wire(t,v=b''):
    return struct.pack('!II',t,len(v))+v
def exact(s,n):
    b=b''
    while len(b)<n:
        x=s.recv(n-len(b))
        if not x: raise RuntimeError('short reply')
        b+=x
    return b
def reply(s):
    t,n=struct.unpack('!II',exact(s,8))
    return t,exact(s,n)
def ping(i):
    with socket.create_connection(addr,5) as s:
        p=wire(13,str(i).encode())
        cut=i%7+1
        s.sendall(p[:cut])
        time.sleep(.003)
        s.sendall(p[cut:])
        if i%2: s.shutdown(socket.SHUT_WR)
        assert reply(s)==(0,b'pong')
def start(*extra):
    p=subprocess.Popen(['build/face_server',str(port),*extra],stdout=subprocess.PIPE,text=True)
    import select
    if not select.select([p.stdout],[],[],30)[0]:
        p.kill();p.wait();raise TimeoutError('startup')
    line=p.stdout.readline().strip()
    assert line.startswith('ready'),line
    print(line,flush=True)
    return p
def stop(p):
    p.terminate()
    try: assert p.wait(timeout=90)==0
    except subprocess.TimeoutExpired:
        p.kill();p.wait();raise
    print('graceful stop OK',flush=True)
def batch(n,func,threads):
    with cf.ThreadPoolExecutor(threads) as ex:
        return list(ex.map(func,range(n)))
def sql(q):
    e=dict(os.environ,MYSQL_PWD=os.environ['FACE_PASS'])
    return subprocess.check_output(['mysql','--no-defaults','--socket='+e['FACE_SOCKET'],
        '-u',e['FACE_USER'],e['FACE_DB'],'-NB','-e',q],env=e,text=True).strip()
def count(name):
    return int(sql("SELECT COUNT(*) FROM attendance JOIN user_info u ON u.id=user_id WHERE username='"+name+"'"))
def invalid(i):
    with socket.create_connection(addr,10) as s:
        s.sendall(wire(8,b'1:N'))
        t,key=reply(s)
        assert t==0
        s.sendall(wire(9,key)+wire(9,b'not an image')+wire(9))
        t,v=reply(s)
        assert t==1 and ('decode' in v.decode() or 'busy' in v.decode()),(t,v)
        return 'decode' in v.decode()
def get_token(s,register=None):
    if register is None:
        s.sendall(wire(8,b'1:N'))
    else:
        s.sendall(wire(2,register.encode())+wire(3,pw.encode())+wire(6))
    t,key=reply(s)
    assert t==0,(t,key)
    return key

def upload(data,t=9):
    return b''.join(wire(t,data[i:i+1000]) for i in range(0,len(data),1000))+wire(t)

def expect_fail(s,word):
    t,v=reply(s)
    assert t==1 and word in v.decode(),(t,v)

def boundaries():
    for payload,word in [(struct.pack('!II',13,1001),'length'),
                         (wire(2,b'early')+wire(3,b'x'*101),'password'),
                         (wire(2,b'early')+wire(3,b'a\0b'),'password')]:
        with socket.create_connection(addr,10) as s:
            s.sendall(payload);expect_fail(s,word)
    with socket.create_connection(addr,10) as s:
        get_token(s);s.sendall(wire(9,b'incorrect'));expect_fail(s,'token')
    with socket.create_connection(addr,10) as s:
        s.sendall(wire(9,get_token(s))+upload(b'x'*(4*1024*1024+1))[:-8]);expect_fail(s,'4 MiB')
    with socket.create_connection(addr,10) as s:
        png=b'\x89PNG\r\n\x1a\n'+struct.pack('!I4sII',13,b'IHDR',5000,5000)+bytes(9)
        s.sendall(wire(9,get_token(s))+upload(png));expect_fail(s,'dimensions')
    with socket.create_connection(addr,35) as s:
        data=Path(A).read_bytes()
        assert len(data)>16384
        s.sendall(wire(9,get_token(s))+upload(data));s.shutdown(socket.SHUT_WR)
        expect_fail(s,'mismatch')
    assert sql('SELECT COUNT(*) FROM face_features')=='0'
    # Saturate anonymous inference with two complete photos, never the whole queue.
    with socket.create_connection(addr,45) as a,socket.create_connection(addr,45) as b:
        for s in (a,b):s.sendall(wire(9,get_token(s))+upload(data)[:-8])
        for s in (a,b):s.sendall(wire(9))
        codes=[reply(s) for s in (a,b)]
        assert all(t==1 for t,v in codes) and sum('busy' in v.decode() for t,v in codes)==1,codes
    print('anonymous scan concurrency cap OK')
    print('TLV >1000, early passwords, bad token, >4 MiB, large PNG, >16KiB half-close + empty gallery OK')
    with socket.create_connection(addr,30) as s,socket.create_connection(addr,30) as progressing:
        started=time.monotonic();s.sendall(wire(13)[:3]);progressing.sendall(wire(13)[:3])
        time.sleep(10)
        progressing.sendall(wire(13)[3:6]);expect_fail(s,'timeout')
        progressing.sendall(wire(13)[6:]);assert reply(progressing)==(0,b'pong')
        elapsed=time.monotonic()-started
        assert 19<=elapsed<27,elapsed
        print('idle timeout %.2fs OK'%elapsed)

def race(name):
    # Both tokens must be issued before either client can reach the UNIQUE index.
    with socket.create_connection(addr,60) as a,socket.create_connection(addr,60) as b:
        keys=[get_token(s,name) for s in (a,b)]
        buf=upload(Path(A).read_bytes(),7)
        for s,k in zip((a,b),keys):s.sendall(wire(7,k)+buf)
        responses=sorted([reply(a),reply(b)])
        assert [t for t,v in responses]==[0,1] and 'already exists' in responses[1][1].decode(),responses
    with socket.create_connection(addr,10) as s:
        s.sendall(wire(2,name.encode())+wire(3,pw.encode())+wire(6));expect_fail(s,'already exists')
    print('concurrent same-name registration + preflight rejection OK')

def saturation():
    # Use authenticated tokens so the anonymous 1:N limit does not mask queue capacity.
    from contextlib import ExitStack
    with ExitStack() as stack:
        clients=[]
        for i in range(42):
            s=stack.enter_context(socket.create_connection(addr,180))
            s.sendall(wire(4,alice.encode())+wire(5,pw.encode())+wire(8))
            t,key=reply(s);assert t==0,(t,key)
            s.sendall(wire(9,key)+upload(Path(B).read_bytes())[:-8]);clients.append(s)
        for s in clients:s.sendall(wire(9))
        ping(0)
        answers=[reply(s) for s in clients]
        assert all(t==1 and ('queue full' in v.decode() or 'mismatch' in v.decode()) for t,v in answers),answers
        busy=sum('queue full' in v.decode() for t,v in answers)
        assert 0<busy<len(clients),busy
        print('42 concurrent authenticated uploads, queue full replies',busy,'OK')

def attend(i):
    name,path=(bob,B) if i%2 else (alice,A)
    result=client('punch',name,path)
    assert result.split()[2]==name,result
    return result.split()[1]

subprocess.run(['build/face_server','--admin',root],input=pw+'\n',text=True,check=True,timeout=10)
p=start()
try:
    assert client('ping')=='pong'
    for port_text in ('9090abc','65536','0','-1'):
        bad=subprocess.run(['build/face_client','ping'],env=dict(os.environ,FACE_PORT=port_text),capture_output=True,timeout=10)
        assert bad.returncode!=0 and 'port' in bad.stderr.decode()
    with open('oversize.bin','wb') as out:out.truncate(4*1024*1024+1)
    assert '4 MiB' in client('scan','oversize.bin',ok=False)
    bad=subprocess.run(['build/face_server','9090abc'],capture_output=True,timeout=10)
    assert bad.returncode!=0 and 'port' in bad.stderr.decode()
    print('strict server/client ports and file size OK')
    base=len(os.listdir('/proc/%d/fd'%p.pid))
    with socket.create_connection(addr,10) as slow:
        slow.sendall(wire(13)[:3])
        batch(200,ping,32)
        slow.sendall(wire(13)[3:])
        assert reply(slow)==(0,b'pong')
    print('200 split pings, 32 threads, stalled peer and half-close OK',flush=True)
    boundaries()
    decoded=sum(batch(500,invalid,12))
    assert decoded>0
    deadline=time.monotonic()+5
    while len(os.listdir('/proc/%d/fd'%p.pid))>base and time.monotonic()<deadline:
        time.sleep(.02)
    end=len(os.listdir('/proc/%d/fd'%p.pid))
    print('500 invalid uploads: decoded/rejected busy',decoded,500-decoded,'fd counts',base,end,flush=True)
    assert end<=base+1
    # Force a post-rename SQL failure inside the disposable test database only.
    def admin_sql(query):
        subprocess.run(['mysql','--no-defaults','--socket='+os.environ['FACE_SOCKET'],'-uroot',os.environ['FACE_DB'],'-e',query],check=True)
    admin_sql("CREATE TRIGGER reject_feature BEFORE INSERT ON face_features FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='rollback test'")
    try:
        assert 'database' in client('register','rollback'+tag,A,ok=False)
        assert not list(Path('.state/f').glob('*')) and sql('SELECT COUNT(*) FROM user_info WHERE is_admin=0')=='0'
    finally:admin_sql('DROP TRIGGER reject_feature')
    print('post-rename transaction rollback and file cleanup OK')
    race(alice)
    assert client('register',bob,B)=='registered '+bob
    saturation()
    assert 'already exists' in client('register',alice,A,ok=False)
    assert 'login failed' in client('mine',alice,ok=False,password='wrong')
    assert 'permission' in client('all',alice,ok=False)
    assert 'permission' in client('punch',root,A,ok=False)
    assert 'mismatch' in client('punch',alice,B,ok=False)
    assert count(alice)==count(bob)==0
    print('registration, duplicate, login, roles, mismatched photo OK',flush=True)
    with cf.ThreadPoolExecutor(2) as ex:
        todo=ex.submit(batch,12,attend,6)
        batch(100,ping,12)
        ids=todo.result(timeout=60)
    assert len(set(ids))==12 and count(alice)==count(bob)==6
    assert bob not in client('mine',alice)
    assert alice in client('all',root)
    assert 'updated'==client('edit',root,ids[0],'2025-03-01 08:15:00')
    stamp='2025-03-01 08:15:00'
    assert 'unchanged'==client('edit',root,ids[0],stamp)
    for invalid_stamp in ['2025-02-29 00:00:00','2025-03-01 24:00:00','2025/02/28 10:10:10','2025-03-01 08:15:00x']:
        client('edit',root,ids[0],invalid_stamp,ok=False)
    assert 'not found' in client('edit',root,'4294967299',stamp,ok=False)
    assert 'permission' in client('edit',alice,ids[0],stamp,ok=False)
    assert stamp in client('mine',alice)
    print('edit invalid/missing/unchanged/unauthorized OK')
    print('12 concurrent real image jobs + 100 pings, 6 rows each, 12 unique IDs, query/edit OK',flush=True)
finally:
    stop(p)
p=start()
try:
    record=client('scan','samples/a2.jpg').split()
    who=record[2]
    assert record[1] not in ids and sql('SELECT username FROM attendance a JOIN user_info u ON a.user_id=u.id WHERE a.id='+str(int(record[1])))==alice
    assert who==alice and count(alice)==7 and count(bob)==6
    assert client('mine',alice).count(alice)==7
    print('restart and 1:N hit',who,flush=True)
finally: stop(p)
p=start('--pdf-cosine')
try:
    assert 'cosine=' in client('punch',alice,A)
    print('explicit --pdf-cosine OK')
finally:stop(p)
assert not list(Path('.state/f').glob('*.tmp.*'))
bad_files=list(Path('.state/f').glob('*.bin'))
assert len(bad_files)==2
bad_files[0].write_bytes(b'broken')
bad_files[1].unlink()
p=start()
try:
    assert 'mismatch' in client('scan',A,ok=False)
    print('corrupt feature isolation OK')
finally:stop(p)
print('PASS')

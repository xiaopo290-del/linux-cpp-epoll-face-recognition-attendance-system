"""只在项目专用测试库运行。测试创建随机用户，保留考勤供查询。"""
import concurrent.futures as cf
import os, secrets, socket, struct, subprocess, time
from pathlib import Path

port = 19093
os.environ['FACE_PORT'] = str(port)
addr = ('127.0.0.1',port)
pw = secrets.token_hex(12)
tag = secrets.token_hex(4)
alice, bob, root = ('a'+tag, 'b'+tag, 'r'+tag)
A, B = 'samples/a.jpg','samples/b.jpg'
def client(*args, ok=True, password=pw):
    p = subprocess.run(['build/face_client',*args], input=password+'\n',
                       text=True, capture_output=True, timeout=40)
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
def start():
    p=subprocess.Popen(['build/face_server',str(port)],stdout=subprocess.PIPE,text=True)
    import select
    if not select.select([p.stdout],[],[],30)[0]:
        p.kill();p.wait();raise TimeoutError('startup')
    line=p.stdout.readline().strip()
    assert line.startswith('ready'),line
    print(line,flush=True)
    return p
def stop(p):
    p.terminate()
    try: assert p.wait(timeout=25)==0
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
        assert t==1 and '解码' in v.decode(),(t,v)
def attend(i):
    name,path=(bob,B) if i%2 else (alice,A)
    result=client('punch',name,path)
    assert result.split()[2]==name,result
    return result.split()[1]

subprocess.run(['build/face_server','--admin',root],input=pw+'\n',text=True,check=True,timeout=10)
p=start()
try:
    assert client('ping')=='pong'
    base=len(os.listdir('/proc/%d/fd'%p.pid))
    with socket.create_connection(addr,5) as slow:
        slow.sendall(wire(13)[:3])
        batch(200,ping,32)
        slow.sendall(wire(13)[3:])
        assert reply(slow)==(0,b'pong')
    print('200 split pings, 32 threads, stalled peer and half-close OK',flush=True)
    batch(500,invalid,12)
    time.sleep(.3)
    end=len(os.listdir('/proc/%d/fd'%p.pid))
    print('500 worker failures returned, fd counts',base,end,flush=True)
    assert end<=base+1
    for user,im in [(alice,A),(bob,B)]:
        assert client('register',user,im)=='registered '+user
    assert '已存在' in client('register',alice,A,ok=False)
    assert '登录失败' in client('mine',alice,ok=False,password='wrong')
    assert '权限' in client('all',alice,ok=False)
    assert '权限' in client('punch',root,A,ok=False)
    assert '不匹配' in client('punch',alice,B,ok=False)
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
    assert '2025-03-01 08:15:00' in client('mine',alice)
    print('12 concurrent real image jobs + 100 pings, 6 rows each, 12 unique IDs, query/edit OK',flush=True)
finally:
    stop(p)
p=start()
try:
    who=client('scan','samples/a2.jpg').split()[2]
    assert who==alice and count(alice)==7 and count(bob)==6
    assert client('mine',alice).count(alice)==7
    print('restart and 1:N hit',who,flush=True)
finally: stop(p)
print('PASS')

"""Настоящий HTML + android.js в Chromium; нативная часть заменена заглушкой, пишущей вызовы."""
import base64, io, json, pathlib, struct, tempfile, wave, zipfile, zlib
from playwright.sync_api import sync_playwright

ASSETS = pathlib.Path(__file__).resolve().parent.parent / 'app/src/main/assets'
html = (ASSETS / 'basket-mania.html').read_text().replace('</body>', '<script src="android.js"></script>\n</body>')

FAKE = """
window.calls=[];let samples=0;
const names=['matchBegin','imageClear','image','sampleAdd','sampleGain','builtinMusic','audioChunk','audioDecode','chart','launch',
'pauseGame','resumeGame','stopGame','armExit','songTime','nowNs','setOpponent','deviceName','addresses','lanHost','lanFind',
'lanJoin','lanSend','lanPing','lanOffset','lanClose','saveBegin','saveChunk','saveFile'];
const ret={sampleAdd:()=>4+samples++,audioDecode:()=>true,chart:()=>true,songTime:()=>1,nowNs:()=>'1000000000',
deviceName:()=>'Phone',addresses:()=>'10.0.0.2',lanHost:()=>true,lanOffset:()=>'500'};
window.AndroidApp={};
for(const n of names)window.AndroidApp[n]=(...a)=>{calls.push([n,...a]);if(n==='lanSend')window.out&&window.out(a[0]);return ret[n]&&ret[n]()};
"""

def chunk(t, d):
    return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))

png = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 8, 8, 8, 2, 0, 0, 0))
       + chunk(b'IDAT', zlib.compress((b'\0' + b'\xff\x80\x00' * 8) * 8)) + chunk(b'IEND', b''))
buf = io.BytesIO()
with wave.open(buf, 'wb') as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(8000); w.writeframes(bytes(48000))
tmp = pathlib.Path(tempfile.mkdtemp())
with zipfile.ZipFile(tmp / 'one.osz', 'w', 8) as z:
    z.writestr('a.wav', buf.getvalue()); z.writestr('bg.png', png); z.writestr('hit.wav', buf.getvalue()[:2044])
    z.writestr('Hard.osu', '[General]\nAudioFilename: a.wav\nMode: 3\n[Metadata]\nTitle:One\nArtist:Me\nVersion:Hard\n'
               '[Difficulty]\nCircleSize:4\nOverallDifficulty:6\n[Events]\n0,0,"bg.png",0,0\n'
               '[TimingPoints]\n0,500,4,2,0,50,1,0\n[HitObjects]\n64,192,1000,128,0,2000:0:0:0:0:hit.wav\n192,192,1000,1,2,0:0:0:0:\n')
with zipfile.ZipFile(tmp / 'skin.osk', 'w') as z:
    z.writestr('skin.ini', '[Mania]\nKeys: 4\n'); z.writestr('mania-note1.png', png); z.writestr('mania-key1.png', png)

with sync_playwright() as p:
    browser = p.chromium.launch(args=['--autoplay-policy=no-user-gesture-required'])
    errors = []

    def open_page():
        page = browser.new_context(viewport={'width': 390, 'height': 844}, has_touch=True, is_mobile=True).new_page()
        page.on('pageerror', lambda e: errors.append(str(e)))
        page.on('console', lambda m: m.type == 'error' and errors.append(m.text))
        page.on('dialog', lambda d: d.accept())
        page.add_init_script(FAKE)
        def route(r):
            if r.request.url.endswith('android.js'):
                r.fulfill(body=(ASSETS / 'android.js').read_text(), content_type='text/javascript; charset=utf-8')
            elif r.request.url.endswith('index.html'):
                r.fulfill(body=html, content_type='text/html; charset=utf-8')
            else:
                r.fulfill(body='')
        page.route('https://app.basket/**', route)
        page.goto('https://app.basket/index.html'); page.wait_for_timeout(700)
        page.touchscreen.tap(195, 600); page.wait_for_selector('#flash', state='detached')  # интро
        return page

    def calls(page, name):
        return page.evaluate('n=>calls.filter(c=>c[0]===n)', name)

    def launched(page, n=1):
        page.wait_for_function(f"calls.filter(c=>c[0]==='launch').length>={n}", timeout=15000)
        return json.loads(calls(page, 'launch')[-1][1])

    result = dict(std=987654, failed=False, score=987654, maxc=2, judged=2, accPts=2, hp=100, cnt=[2, 0, 0, 0, 0, 0], errs=[[10, 0], [6, 0]])

    # Соло: встроенный трек, пауза, результаты.
    a = open_page()
    a.evaluate("start(0)")
    o = launched(a)
    assert o['mt'] is True and o['start'] == '' and calls(a, 'builtinMusic') == [['builtinMusic', 0]]
    chart = json.loads(calls(a, 'chart')[-1][1])
    assert len(chart['notes']) % 6 == 0 and len(chart['notes']) > 600 and chart['od'] == 8
    assert a.evaluate("__bm.back()") and a.evaluate("state") == 'pause' and calls(a, 'pauseGame')
    a.evaluate("$('#pause [data-act=resume]').click()")
    assert a.evaluate("state") == 'play' and calls(a, 'resumeGame')
    a.evaluate("r=>__bm.done(r)", result)
    text = a.inner_text('#rp')
    assert '987654' in text and '100.00%' in text and 'Unstable Rate' in text and '8.0 мс рано' in text, text
    assert a.evaluate("JSON.parse(localStorage.ncp).plays.length") == 1
    a.evaluate("$('#rp [data-act=retry]').click()"); launched(a, 2)
    a.evaluate("toMenu()")
    assert a.evaluate("__bm.back()")  # из списка на главный экран
    assert a.evaluate("__bm.back()") is False
    a.evaluate("$('#ce').click()"); a.evaluate("$('#pf').click()"); a.wait_for_timeout(500)
    saved = calls(a, 'saveFile')
    assert len(saved) == 2 and len(calls(a, 'saveChunk')) >= 2, saved
    a.click('#ava'); assert a.is_visible('#pro'); assert a.evaluate("__bm.back()"); a.wait_for_timeout(400); assert not a.is_visible('#pro')
    print('соло, профиль, сохранение: OK')

    # Импорт карты и скина, моды.
    a.set_input_files('#fm', str(tmp / 'one.osz')); a.wait_for_timeout(1500)
    a.set_input_files('#ski', str(tmp / 'skin.osk')); a.wait_for_timeout(1500)
    a.evaluate("calls.length=0;mods.rate=1.5;mods.mirror=true;start(3)")
    o = launched(a)
    chart = json.loads(calls(a, 'chart')[-1][1])
    assert chart['rate'] == 1.5 and sorted(chart['notes'][0::6]) == [2, 3], chart
    assert o['particles'] is True and calls(a, 'audioDecode') and len(calls(a, 'sampleAdd')) == 1
    assert sorted(c[1] for c in calls(a, 'image'))[:2] == [0, 3], 'картинки скина'
    a.evaluate("toMenu();mods.rate=1;mods.mirror=false")
    print('импорт, скин, моды: OK')

    # Два телефона по Wi-Fi: сообщения заглушки пересылаются между страницами.
    host, guest = open_page(), open_page()
    boxes = {host: [], guest: []}
    host.expose_function('out', lambda s: boxes[guest].append(s))
    guest.expose_function('out', lambda s: boxes[host].append(s))
    def pump(until, limit=200):
        for _ in range(limit):
            for page, box in boxes.items():
                while box:
                    page.evaluate('s=>__bm.line(s)', box.pop(0))
            if host.evaluate(until[0]) and guest.evaluate(until[1]):
                return
            host.wait_for_timeout(100)
        raise AssertionError(('не дождались', until, host.inner_text('#ds'), guest.inner_text('#ds'), errors))
    host.evaluate("$('#db').click();$('[data-wifi=host]').click()")
    guest.evaluate("$('#db').click();$('[data-wifi=find]').click()")
    guest.evaluate("__bm.found([{ip:'10.0.0.2',port:47625,code:'1234',name:'A'}])")
    assert calls(guest, 'lanJoin')
    boxes[host].append('hello\tPhone B')
    pump(("!!net&&net.readyState==='open'", "!!net&&net.readyState==='open'"))
    host.set_input_files('#fm', str(tmp / 'one.osz')); host.wait_for_timeout(1500)
    host.evaluate("start(3)")  # трек попадает в лобби, у гостя его нет
    pump(("true", "!!$('#lob [data-dl]')")); guest.click('#lob [data-dl]')
    pump(("true", "TRACKS.length>3"))
    guest.wait_for_timeout(700); guest.click('#lob [data-a=go]')
    pump(("$('#lp [data-who=\"1\"]>b')?.textContent==='✓'", "true"))
    host.click('#lob [data-a=go]'); host.click('#lob [data-a=go]')
    pump(("calls.some(c=>c[0]==='launch')", "calls.some(c=>c[0]==='launch')"))
    h, g = launched(host), launched(guest)
    assert h['duel'] and g['duel'] and h['nofail'] and int(h['start']) - int(g['start']) == 500, (h['start'], g['start'])
    guest.evaluate("__bm.tick(1234)")
    host.wait_for_timeout(300); pump(("D.peer===1234", "true"))
    host.evaluate("r=>__bm.done(r)", result)
    guest.evaluate("r=>__bm.done(r)", dict(result, score=5000))
    pump(("$('#vd').textContent.includes('Вы победили')", "$('#vd').textContent.includes('Победил соперник')"))
    print('Wi-Fi дуэль с передачей карты: OK')

    assert not errors, errors
    browser.close()
    # игра по кодам: настоящий WebRTC между двумя страницами и общий старт
    browser = p.chromium.launch(args=['--autoplay-policy=no-user-gesture-required', '--disable-features=WebRtcHideLocalIpsWithMdns'])
    x, y = open_page(), open_page()
    for page, m in ((x, 'host'), (y, 'join')):
        page.evaluate(f"$('#db').click();$('[data-sec=s-codes]').click();$('[data-m={m}]').click()")
    x.wait_for_function("$('#out').value", timeout=9000)
    y.fill('#inp', x.input_value('#out')); y.click('[data-m=ok]'); y.wait_for_function("$('#out').value", timeout=9000)
    x.fill('#inp', y.input_value('#out')); x.click('[data-m=ok]')
    x.wait_for_selector('#lob', state='visible'); y.wait_for_selector('#lob', state='visible')
    x.evaluate("start(0)"); y.wait_for_selector('#lob .li.on'); y.click('#lob [data-a=go]')
    x.wait_for_function("$('#lp [data-who=\"1\"]>b')?.textContent==='✓'")
    x.click('#lob [data-a=go]'); x.click('#lob [data-a=go]')
    a, b = launched(x), launched(y)
    assert a['start'] and b['start'], (a['start'], b['start'])
    print('игра по кодам с общим стартом: OK', a['start'], b['start'])
    assert not errors, errors
    browser.close()
print('OK')

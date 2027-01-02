"""Run against the built offline artifact. No server required."""
import os, csv, io, zipfile
from pathlib import Path
from playwright.sync_api import sync_playwright
ROOT=Path(__file__).resolve().parents[1]

def test_camera(page,width):
    camera=page.locator("#camera").element_handle().content_frame()
    def screen(edition):
        camera.wait_for_function("v=>edition===v && panel?.enabled && panel===screenFrame.contentWindow.panel",arg=edition)
        return camera.locator('#display').element_handle().content_frame()
    def press(*keys):
        for key in keys: camera.locator('#'+key).click()
    lcd=screen("revised")
    assert camera.locator("#body").evaluate("img=>img.naturalWidth") == 1448
    assert camera.locator("#stage").get_attribute("data-view")==("camera" if width>700 else "stacked")
    assert "Camera Settings" in lcd.locator("#lcd").inner_text()
    assert page.locator("#diagnostics").is_hidden()
    press("right","right","down","right","right","down","right")
    assert "Shutter + Aperture + ISO" in lcd.locator("#lcd").inner_text()
    page.screenshot(path=ROOT/f'build/lab-{width}.png')
    # Enter 501 frames using a single rear-dial step, then edit the three delay fields.
    press("menu","right","ok","down","down","down","right","ok","right","roller","ok")
    press("down","ok","up","up","left","up","left","up","ok")
    press("menu","right","ok","menu","right","ok")
    review=lcd.locator("#lcd").inner_text()
    assert "501 frames" in review and "01:01:02" in review,review
    press("ok")
    assert lcd.evaluate("[run.api.hg_get(3),run.api.hg_get(7),run.due]")==[501,3662000,3662000]
    press("settings","sim-finish")
    assert "Original settings restored" in lcd.locator("#lcd").inner_text()
    assert lcd.evaluate("run.reviewSamples.length===501 && run.firstShot===3662080")
    press("ok")
    assert lcd.locator("#position").inner_text()=="1 / 501"
    assert "F9" in lcd.locator("#readout").inner_text()
    lcd.locator("#scrub").press("End")
    assert lcd.locator("#position").inner_text()=="501 / 501"
    assert "F2.8" in lcd.locator("#readout").inner_text()
    for version in ("original","current","revised"):
        press("versions")
        camera.locator(f'#choices a[href="#{version}"]').click()
        assert screen(version).locator("#lcd").is_visible()
    assert lcd.locator("#position").inner_text()=="501 / 501"
    press("help")
    with page.expect_download() as download: press("source")
    with zipfile.ZipFile(download.value.path()) as archive:
        for name in ("web/camera/flows/revised/revised.js","web/camera/flows/assets/a7iii.png","src/grail.c"):
            assert archive.read("holy_grail/"+name)==(ROOT/name).read_bytes()
    camera.locator("#guide .close").click()
    press("settings","diagnostics")
    print(f'PASS camera {width} px, three editions, controls, delay, 501 frames, aperture playback and source')

with sync_playwright() as p:
    b=p.chromium.launch(executable_path=os.getenv('CHROMIUM') or None)
    for width,height in [(1200,870),(390,844)]:
        ctx=b.new_context(viewport=dict(width=width,height=height),offline=True)
        page=ctx.new_page()
        errors=[]
        page.on('pageerror',lambda e:errors.append(str(e)))
        page.goto((ROOT/'build/Time-Lapse-Overdrive.html').as_uri())
        test_camera(page,width)
        assert not errors,errors
        assert page.get_by_role('heading',level=1).inner_text()=='Time Lapse Overdrive'
        assert page.locator('#frame').inner_text().endswith('/ 900')
        assert page.evaluate("document.documentElement.scrollWidth<=innerWidth")
        assert page.locator('#clock').bounding_box()['x'] + page.locator('#clock').bounding_box()['width'] < width
        assert page.locator("#option2").is_disabled()
        for mode in ('Adaptive','Fixed'):
            page.get_by_text(mode,exact=True).first.click()
            for sky in ('Sunrise','Sunset'):
                page.locator('#scene button',has_text=sky).click()
                page.locator('#cloud').click()
                assert page.evaluate('rows.every(r=>r.shutter_us<=r.interval_ms*1000-1e6)')
                assert page.evaluate('new Set(rows.map(x=>x.interval_ms)).size>1')==(mode=='Adaptive')
                assert page.evaluate('rows.at(-1).change_ev>0')==(sky=='Sunset')
        page.locator('#option8').select_option("0")
        assert page.evaluate('rows.every(r=>r.shutter_us<=1e6)')
        page.locator('#scene button',has_text='Sunrise').click()
        page.locator('#option1').select_option("0")
        page.locator('#option7').select_option("2")
        assert page.evaluate('rows.every(r=>r.shutter_us<=5e5)')
        page.locator('#reset').click()
        page.locator('#option3').select_option("0")
        assert page.locator('#frame').inner_text().endswith('/ 60')
        page.locator('#prev').click()
        page.locator('#next').click()
        page.locator('#play').click()
        page.wait_for_function("document.getElementById('frame').innerText==='60 / 60'",timeout=5000)
        with page.expect_download() as d: page.locator('#export').click()
        assert d.value.suggested_filename=='Time-Lapse-Overdrive-sunset-fixed.csv'
        records=list(csv.DictReader(io.StringIO(d.value.path().read_text())))
        assert len(records)==60 and records[0]['frame']=='1'
        with page.expect_download() as d: page.locator('#src').click()
        assert d.value.suggested_filename=='Time-Lapse-Overdrive-source.zip'
        with zipfile.ZipFile(d.value.path()) as z: assert 'holy_grail/src/grail.c' in z.namelist() and z.testzip() is None
        def number(field,n):
            page.locator('#'+field).fill(str(n))
            page.locator('#'+field).press("Tab")
        for i,seconds in enumerate([0,0,2,2,10,10]):
            page.locator('#modes button').nth(i).click()
            assert page.evaluate("rows[0].time_ms")==seconds*1000
            assert page.locator('#option2').is_enabled()==bool(i%2)
        page.locator('#option3').select_option('custom')
        number('count',501)
        for field,n in [('hours',1),('minutes',1),('seconds',2)]:number(field,n)
        page.locator('#option6').select_option('3')
        page.locator('#av').select_option('19')
        page.locator('#maxAv').select_option('19')
        assert page.evaluate("rows.length===501 && rows[0].time_ms===3662000 && rows[0].f_number===9")
        assert page.evaluate("rows.every(r=>r.f_number>=2.8 && r.f_number<=9) && rows.at(-1).f_number===2.8")
        assert page.evaluate("document.documentElement.scrollWidth<=innerWidth")
        with page.expect_download() as d: page.locator('#export').click()
        records=list(csv.DictReader(io.StringIO(d.value.path().read_text())))
        assert len(records)==501 and records[0]['time_ms']=='3662000'
        assert records[0]['f_number']=='9' and records[-1]['f_number']=='2.8'
        plot=page.locator('#plot')
        plot.click(position={'x':32,'y':20})
        assert page.locator('#clock').inner_text()=='01:01:02'
        assert page.locator('#aperture').text_content()=='f/9'
        plot.click(position={'x':plot.bounding_box()['width']-8,'y':20})
        assert page.locator('#aperture').text_content()=='f/2.8'
        page.locator('#option6').select_option('4')
        page.locator('#minAv').select_option('12')
        assert page.evaluate("rows.every(r=>r.f_number>=4 && r.f_number<=9)")
        page.locator('#option6').select_option('2')
        assert page.locator('#maxAv').is_hidden()
        assert page.evaluate("rows.every(r=>r.f_number===9)")
        number('hours',99)
        number('count',9999)
        assert page.evaluate("rows.length===9999 && rows.every(r=>Number.isFinite(r.camera_ev))")
        assert int(page.locator('#duration').inner_text().split(':')[0])>99
        number('count',1)
        assert page.locator('#clock').inner_text()=='99:01:02'
        assert page.locator('#frame').inner_text()=='1 / 1'
        page.locator('#reset').click()
        assert page.locator('#frame').inner_text().endswith('/ 900')
        assert page.evaluate("rows[0].time_ms===0 && rows.every(r=>r.f_number===4)")
        assert page.locator('#count').is_hidden()
        page.locator("#back").click()
        assert page.locator("#diagnostics").is_hidden()
        assert not errors,errors
        print(f'PASS browser {width} px, cadence, ramp modes, custom frames, delay, limits, playback, reset and downloads')
        ctx.close()
    b.close()

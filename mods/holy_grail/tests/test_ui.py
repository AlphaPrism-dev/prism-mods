"""Run against the built offline artifact. No server required."""
import os, csv, io, zipfile
from pathlib import Path
from playwright.sync_api import sync_playwright
ROOT=Path(__file__).resolve().parents[1]
with sync_playwright() as p:
    b=p.chromium.launch(executable_path=os.getenv('CHROMIUM') or None)
    for width,height in [(1200,870),(390,844)]:
        ctx=b.new_context(viewport=dict(width=width,height=height),offline=True)
        page=ctx.new_page()
        errors=[]
        page.on('pageerror',lambda e:errors.append(str(e)))
        page.goto((ROOT/'build/Time-Lapse-Overdrive.html').as_uri())
        assert not errors,errors
        assert page.get_by_role('heading',level=1).inner_text()=='Time Lapse Overdrive'
        page.screenshot(path=ROOT/f'build/lab-{width}.png',full_page=True)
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
        page.locator('#reset').click()
        assert page.locator('#frame').inner_text().endswith('/ 900')
        assert not errors,errors
        print(f'PASS browser {width} px, scenarios, cadence, shutter limits, playback, reset, CSV and source downloads')
        ctx.close()
    b.close()

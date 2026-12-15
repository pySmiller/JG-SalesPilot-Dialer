"""Open ASCE Wind and Snow results for a U.S. address or ZIP code.

With --headless, a five-digit ZIP found in asce_cache.json (%LOCALAPPDATA%\\RC Menu) is answered from it at once, and a
ZIP looked up live is saved there. --prefill leads.csv looks up every U.S. ZIP in a leads CSV (its zip column) that is
not cached yet, in one headless browser, printing "Caching ASCE 3 of 12: 10940" for each (JG-ActPilot runs this after
it loads the Vault leads).
"""

import argparse
import csv
import json
import os
import re
import sys
import time
from pathlib import Path


URL = 'https://ascehazardtool.org/'
PACKAGES = Path(os.environ['LOCALAPPDATA']) / 'RC Menu' / 'asce-browser'
# The consumer ZIP (consumer_buillds\release.ps1) carries its own copy beside scripts\.
if (Path(__file__).resolve().parents[2] / 'asce-browser' / 'playwright').is_dir():
    PACKAGES = Path(__file__).resolve().parents[2] / 'asce-browser'
HAZARDS = ('Wind', 'Snow')
CACHE = Path(os.environ['LOCALAPPDATA']) / 'RC Menu' / 'asce_cache.json'


def read_cache():
    try:
        data = json.loads(CACHE.read_text(encoding='utf-8'))
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def save_cache(cache):
    CACHE.parent.mkdir(parents=True, exist_ok=True)
    tmp = CACHE.with_suffix('.tmp')
    tmp.write_text(json.dumps(cache, indent=1, sort_keys=True), encoding='utf-8')
    os.replace(tmp, CACHE)


def lookup(page, query):
    """Location, wind and snow for one ZIP or address."""
    location = search_location(page, query)
    open_wind_and_snow(page)
    return {'location': location, **{hazard.lower(): read_hazard_value(page, hazard) for hazard in HAZARDS}}


def lead_zips(path):
    """The five-digit U.S. ZIPs in a leads CSV, in order, once each (a four-digit one gets its leading zero back)."""
    zips = []
    with open(path, encoding='utf-8-sig', newline='') as f:
        for row in csv.DictReader(f):
            z = (row.get('zip') or '').strip()
            if re.fullmatch(r'[0-9]{4}', z): z = '0' + z
            if re.fullmatch(r'[0-9]{5}', z) and z not in zips: zips.append(z)
    return zips


def prefill(path, browser, Error, TimeoutError):
    cache = read_cache()
    todo = [z for z in lead_zips(path) if z not in cache]
    if not todo:
        print(f'ASCE cached for all lead ZIPs ({len(cache)} saved).', flush=True)
        return 0
    page = browser.new_page(viewport={'width': 1280, 'height': 900})
    done = 0
    for n, z in enumerate(todo, 1):
        print(f'Caching ASCE {n} of {len(todo)}: {z}', flush=True)
        try:
            cache[z] = {**lookup(page, z), 'saved': time.strftime('%Y-%m-%d')}
            save_cache(cache)
            done += 1
        except (Error, TimeoutError, ValueError) as error:
            print(f'ASCE skipped {z}: {str(error).splitlines()[0][:120]}', flush=True)
            page.close()
            page = browser.new_page(viewport={'width': 1280, 'height': 900})
    print(f'ASCE cached for {done} of {len(todo)} new lead ZIPs.', flush=True)
    return 0


def search_location(page, query):
    page.goto(URL, wait_until='domcontentloaded', timeout=30_000)
    address = page.locator('#geocoder_input')
    address.wait_for(state='attached', timeout=25_000)

    for close in (
        page.get_by_role('button', name='Close this consent banner'),
        page.locator('#maintenancePopup .details-popup-close-icon'),
        page.locator('#welcomePopup .details-popup-close-icon'),
    ):
        if close.is_visible():
            close.click(timeout=5_000)

    address.fill(query, timeout=15_000)
    page.locator('#locate-address').click(timeout=15_000)

    geocoder = page.locator('#geocoderContainer')
    is_zip = re.fullmatch(r'[0-9]{5}', query) is not None
    # Match the ZIP itself, excluding neighborhood suggestions within the ZIP.
    pattern = rf'^{re.escape(query)},\s+[^,]+,\s+[A-Z]{{2}},\s+USA$' if is_zip else r'^.+,\s+USA$'
    result = geocoder.get_by_role('menuitem', name=re.compile(pattern)).filter(visible=True)
    requested = page.get_by_role('heading', name='Requested Data').filter(visible=True)
    # Search sometimes resolves the location directly while suggestions are still refreshing.
    requested.or_(result.first).first.wait_for(timeout=20_000)
    if not requested.is_visible():
        matches = {' '.join(text.split()) for text in result.all_text_contents()}
        if len(matches) > 1:
            raise ValueError(f'ASCE returned more than one U.S. result for {query}. Enter a more specific address or ZIP code.')
        if matches:
            geocoder.get_by_role('menuitem', name=next(iter(matches)), exact=True).filter(visible=True).first.click()
        requested.wait_for(timeout=15_000)
    location = address.input_value()
    if not location or (is_zip and not location.startswith(f'{query},')):
        raise ValueError(f'ASCE displayed an unexpected location for {query}.')
    return location


def open_wind_and_snow(page):
    page.locator('#risk-level-selector').select_option('2')
    for hazard in HAZARDS:
        checkbox = page.locator(f'input#{hazard}')
        if not checkbox.is_checked():
            page.locator(f'label[for="{hazard}"]').click()
        if not checkbox.is_checked():
            raise ValueError(f'ASCE did not select {hazard}.')
    page.locator('#criteria').get_by_text(re.compile(r'^view results$', re.I)).click(timeout=15_000)
    page.get_by_text(re.compile(r'^full report$', re.I)).filter(visible=True).first.wait_for(timeout=20_000)


def read_hazard_value(page, hazard):
    label = page.locator('.loads-container__label').filter(has_text=re.compile(rf'^{re.escape(hazard)}$'))
    card = page.locator('.loads-container').filter(has=label, visible=True)
    # A Special Wind Region shows a second, load-failed line beside the value: read the value.
    value = card.locator('.loads-container__main-details:not(.load-failed)').filter(
        has_text=re.compile(r'\S'), has_not_text=re.compile(r'retrieving data', re.I), visible=True,
    )
    return ' '.join(value.inner_text(timeout=45_000).split()).replace('lb/ft2', 'lb/ft²')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('location', nargs='?', help='Five-digit U.S. ZIP code or a full street address in quotes')
    parser.add_argument('--headless', action='store_true', help='Print the resolved location without an Edge window')
    parser.add_argument('--prefill', metavar='LEADS_CSV', help='Cache wind and snow for every U.S. ZIP in this leads CSV')
    options = parser.parse_args()
    if options.prefill:
        sys.path.append(str(PACKAGES))
        try:
            from playwright.sync_api import Error, TimeoutError, sync_playwright
        except ImportError:
            print(f'Playwright is missing from {PACKAGES}.', file=sys.stderr)
            return 1
        try:
            with sync_playwright() as driver:
                browser = driver.chromium.launch(channel='msedge', headless=True, chromium_sandbox=True)
                try:
                    return prefill(options.prefill, browser, Error, TimeoutError)
                finally:
                    if browser.is_connected():
                        browser.close()
        except (OSError, Error) as error:
            print(f'ASCE caching failed. {error}', file=sys.stderr)
            return 1
    try:
        query = (options.location if options.location is not None else input('Enter a U.S. address or ZIP code: ')).strip()
    except (EOFError, KeyboardInterrupt):
        return 1
    if not query or (query.isdigit() and not re.fullmatch(r'[0-9]{5}', query)):
        parser.error('Enter a full U.S. address or a five-digit ZIP code, including any leading zero.')

    cached = read_cache().get(query) if options.headless and re.fullmatch(r'[0-9]{5}', query) else None
    if cached and all(cached.get(k) for k in ('location', 'wind', 'snow')):
        print(cached['location'], flush=True)
        print('Opened Wind and Snow results for Risk Category II (saved).', flush=True)
        for hazard in HAZARDS:
            print(f'{hazard}: {cached[hazard.lower()]}', flush=True)
        return 0

    sys.path.append(str(PACKAGES))
    try:
        from playwright.sync_api import Error, TimeoutError, sync_playwright
    except ImportError:
        print(f'Playwright is missing from {PACKAGES}.', file=sys.stderr)
        return 1

    try:
        with sync_playwright() as driver:
            browser = driver.chromium.launch(channel='msedge', headless=options.headless, chromium_sandbox=True)
            try:
                page = browser.new_page(viewport={'width': 1280, 'height': 900})
                location = search_location(page, query)
                print(location, flush=True)
                open_wind_and_snow(page)
                print('Opened Wind and Snow results for Risk Category II.', flush=True)
                found = {'location': location}
                for hazard in HAZARDS:
                    found[hazard.lower()] = read_hazard_value(page, hazard)
                    print(f'{hazard}: {found[hazard.lower()]}', flush=True)
                if options.headless and re.fullmatch(r'[0-9]{5}', query):
                    try:
                        cache = read_cache()
                        cache[query] = {**found, 'saved': time.strftime('%Y-%m-%d')}
                        save_cache(cache)
                    except OSError:
                        pass  # The values are shown; only the saving failed.
                if not options.headless:
                    print('Close the Edge window when finished.', flush=True)
                    try:
                        page.wait_for_event('close', timeout=0)
                    except Error:
                        if not page.is_closed() and browser.is_connected():
                            raise
            finally:
                if browser.is_connected():
                    browser.close()
    except TimeoutError:
        print(f'ASCE did not finish the lookup for {query} in time.', file=sys.stderr)
        return 1
    except (Error, ValueError) as error:
        print(f'ASCE ZIP lookup failed. {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())

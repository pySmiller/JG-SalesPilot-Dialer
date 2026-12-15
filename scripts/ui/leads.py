"""Leads from leads.csv: names, places, ZIP codes and search."""
import re

from rc_add_lead import added_at, digits


def latest_lead_record(records):
    if not records:
        return None, None
    latest_row = records[-1]
    latest_time = None
    for row in records:
        added = added_at(row)
        if added is not None and (latest_time is None or added >= latest_time):
            latest_row, latest_time = row, added
    return latest_row, latest_time


def lead_name(row):
    return ' '.join(part for part in (row['first'].strip(), row['last'].strip()) if part) or 'Name unavailable'


STATES = dict(pair.split(':') for pair in (
    'alabama:AL,alaska:AK,arizona:AZ,arkansas:AR,california:CA,colorado:CO,connecticut:CT,delaware:DE,'
    'district of columbia:DC,florida:FL,georgia:GA,hawaii:HI,idaho:ID,illinois:IL,indiana:IN,iowa:IA,'
    'kansas:KS,kentucky:KY,louisiana:LA,maine:ME,maryland:MD,massachusetts:MA,michigan:MI,minnesota:MN,'
    'mississippi:MS,missouri:MO,montana:MT,nebraska:NE,nevada:NV,new hampshire:NH,new jersey:NJ,'
    'new mexico:NM,new york:NY,north carolina:NC,north dakota:ND,ohio:OH,oklahoma:OK,oregon:OR,'
    'pennsylvania:PA,puerto rico:PR,rhode island:RI,south carolina:SC,south dakota:SD,tennessee:TN,'
    'texas:TX,utah:UT,vermont:VT,virginia:VA,washington:WA,west virginia:WV,wisconsin:WI,wyoming:WY'
).split(','))


def abbreviate_state(location):
    """Shorten the state only, so the town in 'Kansas, Oklahoma' keeps its name."""
    parts = [part.strip() for part in location.split(',')]
    for index in range(len(parts) - 1, 0, -1):
        if re.fullmatch(r'USA|United States|[0-9]{5}(-[0-9]{4})?', parts[index]):
            continue
        match = re.fullmatch(r'(.+?)(\s+[0-9]{5}(?:-[0-9]{4})?)?', parts[index])
        if match and match[1].lower() in STATES:
            parts[index] = STATES[match[1].lower()] + (match[2] or '')
        break
    return ', '.join(parts)


def lead_zip(row):
    """The CSV drops the leading zero of some ZIP codes."""
    text = row['zip'].strip()
    return text.zfill(5) if re.fullmatch(r'[0-9]{4}', text) else text


def lead_summary(row):
    place = row['city'].strip()
    state = row['state'].strip()
    place = ', '.join(part for part in (place, STATES.get(state.lower(), state)) if part)
    place = ' '.join(part for part in (place, lead_zip(row)) if part)
    return ' · '.join(part for part in (lead_name(row), row['phone'].strip(), place) if part)


def search_leads(records, query, limit=8):
    """Match pieces of the first name, last name or phone. Names that start with the text come first."""
    query = ' '.join(query.lower().split())
    if not query:
        return []
    # Without letters the whole text is one phone number, spaces and punctuation included.
    words = query.split() if re.search(r'[^\W\d_]', query) else [query]
    found = []
    for row in records:
        first, last = row['first'].strip().lower(), row['last'].strip().lower()
        phone = digits(row['phone'])
        score = 0
        for word in words:
            number = digits(word)
            if number and not re.search(r'[^\W\d_]', word):
                if number not in phone:
                    break
                score += 0 if phone.startswith(number) else 1
            elif first.startswith(word):
                score += 0
            elif last.startswith(word) or any(part.startswith(word) for part in f'{first} {last}'.split()):
                score += 1
            elif word in first or word in last:
                score += 2
            else:
                break
        else:
            found.append((score, first, last, row))
    found.sort(key=lambda item: item[:3])
    return [item[3] for item in found[:limit]]


def act_customer(row, query):
    """Customer details for ACT, as far as they are known. row is the chosen lead or None; query is the ZIP or address."""
    details = dict.fromkeys(('first', 'last', 'address', 'city', 'state', 'zip'), '')
    home = dict(details)
    if row is not None:
        state = row['state'].strip()
        home.update(first=row['first'].strip(), last=row['last'].strip(), city=row['city'].strip(),
                    state=STATES.get(state.lower(), state), zip=lead_zip(row))
        details.update(first=home['first'], last=home['last'])
    query = re.sub(r',?\s*(?:USA|United States)$', '', query.strip(), flags=re.IGNORECASE)
    if re.fullmatch(r'[0-9]{5}', query):
        details['zip'] = query
        if home['zip'][:5] == query:  # The building is where the lead lives, so the lead's city and state fit.
            details.update(city=home['city'], state=home['state'])
        return details
    match = re.fullmatch(r'(?:(.*\d.*),\s*)?([^,\d]+),\s*([A-Za-z][A-Za-z ]*?)(?:,?\s+([0-9]{5})(?:-[0-9]{4})?)?', query)
    if match is not None:
        state = STATES.get(match[3].lower(), match[3].upper())
        if state in STATES.values():
            details.update(address=(match[1] or '').strip(), city=match[2].strip(), state=state, zip=match[4] or '')
    return details

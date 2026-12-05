"""Build a preview dictionary from public Wikidata; never called by the IME."""
import argparse
from datetime import date, datetime, timedelta, timezone
import json
import os
from pathlib import Path
import re
import tempfile
import time
import unicodedata
from urllib.error import HTTPError
from urllib.parse import urlencode
from urllib.request import HTTPRedirectHandler, Request, build_opener

VIEWS = "https://wikimedia.org/api/rest_v1/metrics/pageviews/top/ja.wikipedia.org/all-access/"
DATA = "https://www.wikidata.org/w/api.php"
UA = "mozc-date-trend-preview/0.1 (https://github.com/hglasswater-boop/mozc-date)"
LIMIT = 120
BATCH = 20
MAX_ROWS = 80
MAX_BYTES = 8 * 1024 * 1024
QID = re.compile(r"Q[1-9][0-9]{0,12}")
SURFACE = re.compile(r"[ぁ-ゖァ-ヺー々一-龯A-Za-z0-9・ ]{2,32}")
JAPANESE = re.compile(r"[ぁ-ゖァ-ヺ一-龯]")
HIRA = re.compile(r"[ぁ-ゖー]{2,40}")

class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, request, fp, code, message, headers, newurl):
        return None

def fetch(url):
    opener = build_opener(NoRedirect())
    for attempt in range(3):
        retry = None
        try:
            with opener.open(
                Request(url, headers={"User-Agent": UA, "Accept": "application/json"}),
                timeout=15
            ) as res:
                data = res.read(MAX_BYTES + 1)
                retry_header = res.headers.get("Retry-After")
        except HTTPError as error:
            if error.code not in {429, 503}:
                raise
            retry = error.headers.get("Retry-After") or 5
        else:
            if len(data) > MAX_BYTES:
                raise ValueError("upstream response exceeded budget")
            j = json.loads(data)
            if not isinstance(j, dict):
                raise ValueError("upstream did not return an object")
            if "error" not in j:
                return j
            if j["error"].get("code") not in {"maxlag", "ratelimited"}:
                raise ValueError("upstream API error")
            retry = retry_header or 5
        if attempt == 2:
            break
        # Don't hammer an overloaded service, or wait indefinitely.
        if not str(retry).isdecimal() or int(retry) > 20:
            break
        time.sleep(max(5, int(retry)))
    raise ValueError("upstream rate-limited or lagging; keep the previous snapshot")

def view_ranks(day, get=fetch):
    url = VIEWS + day.strftime("%Y/%m/%d")
    articles = get(url)["items"][0]["articles"]
    ranks = {}
    for row in articles:
        name, rank = row["article"].replace("_", " "), row["rank"]
        if type(rank) is int and 0 < rank <= 1000 and SURFACE.fullmatch(name):
            ranks.setdefault(name, rank)
    if not ranks:
        raise ValueError("empty pageview response")
    return ranks

def reading(text):
    if not isinstance(text, str):
        return None
    text = unicodedata.normalize("NFKC", text).replace(" ", "").replace("・", "")
    text = "".join(chr(ord(c)-0x60) if "ァ" <= c <= "ヶ" else c for c in text)
    return text if HIRA.fullmatch(text) else None

def entry(qid, item, allowed):
    if not QID.fullmatch(qid) or item.get("missing") is not None:
        return None
    title = item.get("sitelinks", {}).get("jawiki", {}).get("title")
    label = item.get("labels", {}).get("ja", {}).get("value")
    if title not in allowed or label != title or not JAPANESE.search(label):
        return None
    claims = item.get("claims", {}).get("P1814", [])
    reads = set()
    for claim in claims:
        if claim.get("rank") == "deprecated" or claim.get("qualifiers"):
            continue
        snak = claim.get("mainsnak", {})
        v = snak.get("datavalue", {})
        if snak.get("snaktype") == "value" and v.get("type") == "string":
            r = reading(v.get("value"))
            if r:
                reads.add(r)
    # Pure kana labels are not helpful conversion candidates for this pilot;
    # do not guess a reading or privilege one of several documented readings.
    if len(reads) != 1 or reading(label) is not None:
        return None
    return {"reading": next(iter(reads)), "word": label, "wikidata": qid}

def build(day, get=fetch):
    today = view_ranks(day, get)
    older = view_ranks(day - timedelta(days=7), get)
    ranked = sorted(today, key=today.__getitem__)
    titles = [t for t in ranked if older.get(t, 1001) - today[t] >= 20][:LIMIT]
    found = {}
    for start in range(0, len(titles), BATCH):
        batch = titles[start:start+BATCH]
        query = urlencode({"action":"wbgetentities", "sites":"jawiki", "titles":"|".join(batch),
                           "props":"labels|claims|sitelinks", "languages":"ja",
                           "sitefilter":"jawiki", "format":"json", "maxlag":5})
        raw = get(DATA + "?" + query)["entities"]
        for qid, item in raw.items():
            row = entry(qid, item, batch)
            if row:
                found.setdefault(row["word"], row)
    rows = [found[w] for w in titles if w in found][:MAX_ROWS]
    if not rows:
        raise ValueError("no eligible readings; keep the last successful snapshot")
    return {"format":1, "state":"preview-only", "data_license":"CC0-1.0",
            "as_of":day.isoformat(), "expires_on":(day+timedelta(days=21)).isoformat(),
            "scanned":len(titles), "entries":rows}

def write_atomic(path, data):
    with tempfile.NamedTemporaryFile("w", encoding="utf-8", newline="\n",
                                     dir=path.parent, delete=False) as f:
        name = f.name
        try:
            json.dump(data, f, ensure_ascii=False, sort_keys=True, indent=2)
            f.write("\n")
            f.flush()
            os.fsync(f.fileno())
        except BaseException:
            f.close()
            os.unlink(name)
            raise
    try:
        os.replace(name, path)
    finally:
        if os.path.exists(name):
            os.unlink(name)

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--date", type=date.fromisoformat,
                   default=lambda: datetime.now(timezone.utc).date() - timedelta(days=2))
    p.add_argument("--output", type=Path, required=True, help="Review JSON; not installed in Mozc")
    args = p.parse_args()
    day = args.date() if callable(args.date) else args.date
    data = build(day)
    write_atomic(args.output, data)
    print(f'{data["as_of"]}: {len(data["entries"])} / {data["scanned"]} accepted (preview only)')

if __name__ == "__main__":
    main()

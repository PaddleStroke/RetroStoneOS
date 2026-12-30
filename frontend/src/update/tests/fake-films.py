#!/usr/bin/env python3
"""Stand-in for Wikipedia and Wikidata in the tests of rsos-covers' films
(films_test.sh, make check-video): a few articles, answers in the shape of the
real ones. fake-films.py PORT LOG: every request goes into LOG."""
import http.server
import json
import struct
import sys
import urllib.parse
import zlib

PORT, LOG = int(sys.argv[1]), sys.argv[2]
ME = "http://127.0.0.1:%d" % PORT


def png(w, h):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = b"".join(b"\0" + bytes((40, y * 255 // h, 90)) * w for y in range(h))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


# title: (description, introduction, item, poster)
ARTICLES = {
    "Heat": ("Energy in transit", "In thermodynamics, heat is energy in transfer.", "Q44432", None),
    "Heat (1995 film)": ("Crime drama film by Michael Mann", "Heat is a 1995 American epic crime drama film written and "
                         "directed by Michael Mann. " + "It is long & <good>. " * 60, "Q42198", "heat.png"),
    "The Matrix": ("1999 film by the Wachowskis", "The Matrix is a 1999 science fiction action film.", "Q83495",
                   "matrix.png"),
    "Seven (1995 film)": ("1995 film by David Fincher", "Seven is a 1995 American crime thriller film directed by David "
                          "Fincher.", "Q190908", "seven.png"),
    "Star Wars (film)": ("1977 film by George Lucas", "Star Wars is a 1977 American film.", "Q17738", "star.png"),
    "Wonder Woman": ("DC Comics character", "Wonder Woman is a superheroine.", "Q338430", None),
    "Wonder Woman 1984": ("2020 film by Patty Jenkins", "Wonder Woman 1984 is a 2020 film.", "Q50650187", "ww.png"),
    "Breaking Bad": ("American crime drama TV series (2008\u20132013)", "Breaking Bad is an American crime drama "
                     "television series.", "Q1079", "bad.png"),
    "List of Breaking Bad episodes": ("Episodes of American television drama", "Breaking Bad.", "Q126004", None),
    "Holiday (1938 film)": ("1938 film by George Cukor", "Holiday is a 1938 American romantic comedy film directed by "
                            "George Cukor.", "Q528473", "h38.png"),
    "Holiday (2006 film)": ("2006 film", "Holiday is a 2006 Indian film.", None, None),
    "Birthday (2019 film)": ("2019 South Korean film", "Birthday is a 2019 film.", "Q1", "b.png"),
    # nothing in the data set, a poster that is not a picture
    "Quiet Story": (None, "Quiet Story is a 1987 British science fiction comedy film directed by Ann Example and "
                    "starring Bob Example.", None, "broken.png"),
    "Heat (soundtrack)": ("Soundtrack album to the 1995 film Heat", "Heat is an album.", "Q5693182", "x.png"),
}
REDIRECTS = {"Star Wars A New Hope": "Star Wars (film)"}
SEARCH = {
    "Se7en 1995 film": ["Seven (1995 film)"],
    "Holiday film": ["Holiday (1938 film)", "Holiday (2006 film)", "Heat (soundtrack)"],
    "Birthday party 2019 film": ["Birthday (2019 film)"],
    "Wonder Woman 1984 film": ["Wonder Woman", "Wonder Woman 1984"],
    # without a short description the titles alone do not say it is a film
    "Quiet Story film": ["Quiet Story"],
}
FACTS = {
    "Q42198": dict(date="1995-01-01T00:00:00Z", min="170", genres="action film|crime film|heist film",
                   directors="Michael Mann", scores="84%|76/100|B"),
    "Q83495": dict(date="1999-03-31T00:00:00Z", min="136", genres="science fiction film|action film",
                   directors="Lana Wachowski|Lilly Wachowski", scores="8.7/10"),
    "Q1079": dict(date="2008-01-20T00:00:00Z", genres="drama television series|crime television series",
                  directors="A B|C D"),
}
# the box of facts at the top of an article
BOX = {
    "Seven (1995 film)": "{{Infobox film\n| name = Seven\n| runtime = 127 minutes<!-- 126:58 --><ref>{{cite|t=1}}</ref>\n}}",
    "Quiet Story": "{{Infobox film\n|runtime={{Duration|h=1|m=30}}\n}}",
    "Holiday (1938 film)": "{{Infobox film\n| screenplay = runtime\n| runtime        = 1 hour 35 minutes\n}}",
    "Breaking Bad": "{{Infobox television\n| runtime = 43\u201358 minutes\n}}",
}
state = {"busy": 1}


class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def answer(self, code, body, **headers):
        self.send_response(code)
        for k, v in headers.items():
            self.send_header(k.replace("_", "-"), v)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path, _, query = self.path.partition("?")
        q = dict(urllib.parse.parse_qsl(query))
        with open(LOG, "a", encoding="utf-8") as f:
            f.write("%s %s agent=%s\n" % (path, json.dumps(q, ensure_ascii=False), self.headers["User-Agent"]))
        if path == "/img/broken.png":
            return self.answer(200, b"<html>not a picture</html>")
        if path.startswith("/img/"):
            return self.answer(200, png(300, 450))
        if path == "/sparql":
            # "too many requests", once
            if state["busy"]:
                state["busy"] -= 1
                return self.answer(429, b"", Retry_After="1")
            rows = []
            for item, facts in FACTS.items():
                if "wd:%s " % item in q["query"]:
                    row = {"f": {"value": "http://www.wikidata.org/entity/" + item}}
                    row.update({k: {"value": v} for k, v in facts.items()})
                    rows.append(row)
            return self.answer(200, json.dumps({"results": {"bindings": rows}}).encode())
        if path != "/w/api.php":
            return self.answer(404, b"")
        out = {"pages": []}
        texts = "extracts" in q["prop"]
        if "gsrsearch" in q:
            titles = SEARCH.get(q["gsrsearch"], [])
        elif "pageids" in q:
            titles = [list(ARTICLES)[int(i) - 1] for i in q["pageids"].split("|")]
        else:
            titles = q["titles"].split("|")
            out["redirects"] = [{"from": t, "to": REDIRECTS[t]} for t in titles if t in REDIRECTS]
            titles = list(dict.fromkeys(REDIRECTS.get(t, t) for t in titles))
        for i, t in enumerate(titles):
            if t not in ARTICLES:
                out["pages"].append({"ns": 0, "title": t, "missing": True})
                continue
            desc, text, item, poster = ARTICLES[t]
            p = {"pageid": list(ARTICLES).index(t) + 1, "ns": 0, "title": t}
            if "gsrsearch" in q:
                p["index"] = i + 1
            if "description" in q["prop"] and desc:
                p["description"] = desc
            if "pageprops" in q["prop"] and item:
                p["pageprops"] = {"wikibase_item": item}
            if "pageimages" in q["prop"] and poster:
                p["thumbnail"] = {"source": "%s/img/%s?utm_source=x" % (ME, poster), "width": 300, "height": 450}
            if texts:
                p["extract"] = text
            if "revisions" in q["prop"]:
                p["revisions"] = [{"slots": {"main": {"contentmodel": "wikitext", "content": BOX.get(t, "")}}}]
            out["pages"].append(p)
        out["pages"].reverse()
        self.answer(200, json.dumps({"batchcomplete": True, "query": out}).encode())


http.server.ThreadingHTTPServer(("127.0.0.1", PORT), H).serve_forever()

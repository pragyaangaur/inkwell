"""Test discovery against local responses, without contacting either service."""
import json
import os
import runpy
import tempfile
from pathlib import Path

worker = Path(__file__).resolve().parents[1] / "rootfs/usr/local/bin/arxiv-fetch"
api = runpy.run_path(str(worker))
fetch = api["fetch"]
assert api["query"]("search", "solar wind") == {"search_query": "all:solar AND all:wind", "sortBy": "relevance"}
assert api["query"]("subject", "cs.AI") == {"search_query": "cat:cs.AI", "sortBy": "submittedDate"}
assert api["query"]("id", "hep-th/9901001") == {"id_list": "hep-th/9901001"}

feed = b"""<feed xmlns="http://www.w3.org/2005/Atom">
<entry><id>http://arxiv.org/abs/1706.03762v3</id><title>A &amp; B</title>
<author><name>First</name></author><summary>Line one
line two</summary></entry>
<entry><id>https://arxiv.org/abs/hep-th/9901001v1</id><title>Second</title></entry></feed>"""
rows = api["papers"](feed)
assert rows[0].split("\t") == ["1706.03762", "A & B", "First", "", "Line one line two"]
assert rows[1].split("\t") == ["hep-th/9901001", "Second", "", "", ""]
assert api["papers"](feed, "1706.03762v3")[0].startswith("1706.03762v3\t")
assert not api["papers"](b'<feed xmlns="http://www.w3.org/2005/Atom"/>')

paper = dict(title="Sample", authors=[], publishedAt="2026-03-12", summary="Abstract")
ranking = json.dumps([{"paper": dict(paper, id=i)} for i in ("../bad", "2401.12345", "1901.00123")]).encode()
calls = []


def download(url):
    calls.append(url)
    if len(calls) > 1:
        raise OSError("offline")
    return ranking


with tempfile.TemporaryDirectory() as tmp:
    fetch.__globals__.update(CACHE=Path(tmp), download=download)
    rows, status = fetch("trending", "")
    assert status == 0 and [r.split("\t")[0] for r in rows] == ["2401.12345", "1901.00123"]
    assert fetch("trending", "") == (rows, 0) and calls == [api["TRENDING"]]
    os.utime(Path(tmp) / "trending", (1, 1))
    assert fetch("trending", "") == (rows, 2)
    assert len(calls) == 2

print("PASS arXiv queries, Atom entries, ranking and offline fallback")

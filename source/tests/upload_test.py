# SPDX-License-Identifier: GPL-3.0-or-later
"""Uses the DriveManager upload page the way the browser script does."""
import http.client, json, os, sys, urllib.parse

port, root = int(sys.argv[1]), sys.argv[2]
def request(method, path, body=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    c.request(method, path, body=body)
    r = c.getresponse()
    data = r.read()
    c.close()
    return r.status, data

status, page = request("GET", "/")
assert status == 200 and b"DriveManager" in page and b"/upload/" in page
blob = os.urandom(700_000)
status, _ = request("PUT", "/upload/payloads/" + urllib.parse.quote("my payload.elf"), blob)
assert status == 201, status
assert open(os.path.join(root, "payloads", "my payload.elf"), "rb").read() == blob
status, _ = request("PUT", "/upload/packages/Game.pkg", b"PKG" * 1000)
assert status == 201
for bad in ("/upload/payloads/..%2Fescape.elf", "/upload/payloads/.hidden", "/upload/other/x.elf",
            "/upload/payloads/a%2Fb"):
    status, _ = request("PUT", bad, b"x")
    assert status == 400, (bad, status)
assert not os.path.exists(os.path.join(root, "escape.elf"))
status, listing = request("GET", "/list")
listing = json.loads(listing)
assert listing["payloads"] == [{"name": "my payload.elf", "size": 700_000}], listing
assert listing["packages"] == [{"name": "Game.pkg", "size": 3000}]
status, _ = request("GET", "/nothing")
assert status == 404
print("upload test passed")

# SPDX-License-Identifier: GPL-3.0-or-later
"""Talks to the DriveManager FTP server the way a desktop FTP client would."""
import ftplib, io, os, sys

port, root = int(sys.argv[1]), sys.argv[2]
ftp = ftplib.FTP()
ftp.connect("127.0.0.1", port, timeout=10)
ftp.login("anything", "anything")
assert ftp.pwd() == "/"
assert "hello.txt" in ftp.nlst()
listing = []
ftp.retrlines("LIST", listing.append)
assert any(line.endswith(" hello.txt") and line.startswith("-") for line in listing), listing
data = io.BytesIO()
ftp.retrbinary("RETR hello.txt", data.write)
assert data.getvalue() == b"hello from the console\n"
assert ftp.size("hello.txt") == 23

ftp.mkd("payloads")
ftp.cwd("payloads")
assert ftp.pwd() == "/payloads"
blob = os.urandom(300_000)
ftp.storbinary("STOR test.elf", io.BytesIO(blob))
assert open(os.path.join(root, "payloads", "test.elf"), "rb").read() == blob
# Resume a download part way.
part = io.BytesIO()
ftp.retrbinary("RETR test.elf", part.write, rest=1000)
assert part.getvalue() == blob[1000:]
ftp.rename("test.elf", "renamed.elf")
assert ftp.nlst() == ["renamed.elf"]
# Paths cannot climb above the served root.
ftp.cwd("../../../..")
assert ftp.pwd() == "/"
ftp.cwd("/payloads")
ftp.delete("renamed.elf")
ftp.cwd("..")
ftp.rmd("payloads")
assert not os.path.exists(os.path.join(root, "payloads"))
try:
    ftp.cwd("missing")
    raise SystemExit("cwd into a missing folder should fail")
except ftplib.error_perm:
    pass
ftp.quit()
print("ftp test passed")

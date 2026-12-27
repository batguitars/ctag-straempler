"""gzip_page.py PAGE OUT: the web page compressed, the same bytes for the same page (no time in it)"""
import gzip
import sys

with open(sys.argv[1], "rb") as f:
    page = f.read()
with open(sys.argv[2], "wb") as f:
    f.write(gzip.compress(page, 9, mtime=0))

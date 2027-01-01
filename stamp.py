"""Run before publishing docs/. Adds each style and script's hash to its link, so browsers never mix an old one with a new page."""
import hashlib, pathlib, re
docs = pathlib.Path(__file__).parent / "docs"; page = docs / "index.html"
link = lambda m: f'{m[1]}="{m[2]}?v={hashlib.sha256((docs / m[2]).read_bytes()).hexdigest()[:8]}"'
page.write_text(re.sub(r'(href|src)="([\w-]+\.(?:css|js))(?:\?v=\w+)?"', link, page.read_text()))

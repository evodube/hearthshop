#!/usr/bin/env python3
"""Packs the Magelight pages (assets/magelight/Hearthshop/views) into one self-contained HTML file with their sample
data, to look at in a browser or share as a preview: the ledger, and the workshop bar in a layer over it.

    python3 tools/magelight_preview.py [out.html]
"""
import base64
import html
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
VIEWS = ROOT / 'assets' / 'magelight' / 'Hearthshop' / 'views'
FONTS = '<link rel="preconnect" href="https://fonts.googleapis.com"><link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Cormorant+Garamond:ital,wght@0,600;1,500&family=Inter:ital,wght@0,400;0,600;1,400&display=swap">'


def inline(folder, css_name, extra_head=''):
    page = (VIEWS / folder / 'index.html').read_text(encoding='utf-8')
    css = (VIEWS / folder / css_name).read_text(encoding='utf-8')
    css = re.sub(r'@font-face\s*\{[^}]*\}\s*', '', css)  # (the bundled fonts: Google's copies in a browser)

    def image(m):  # (the page's own pictures, inlined)
        f = (VIEWS / folder / m.group(1)).resolve()
        kind = 'jpeg' if f.suffix in ('.jpg', '.jpeg') else f.suffix[1:]
        return 'url("data:image/' + kind + ';base64,' + base64.b64encode(f.read_bytes()).decode() + '")'
    css = re.sub(r'url\("(\.\./\.\./img/[^"]+)"\)', image, css)
    page = page.replace(f'<link rel="stylesheet" href="{css_name}">', FONTS + '<style>' + css + '</style>' + extra_head)

    def script(m):
        src = m.group(1)
        return '<script>' + (VIEWS / folder / src).resolve().read_text(encoding='utf-8') + '</script>'
    return re.sub(r'<script src="([^"]+)"></script>', script, page)


def main():
    out = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / 'build' / 'magelight-preview.html'
    hud = inline('hud', 'hud.css', '<style>body{background:transparent}</style>')
    ledger = inline('ledger', 'ledger.css')
    switch = ('<div class="preview-only" id="pv"><button class="on" data-pv="ledger">The ledger</button><button data-pv="hud">The workshop bar</button>'
              '<span style="align-self:center;padding:0 8px;color:#6e7f72">Sample data; silhouettes stand in for Phantasm\'s pictures</span></div>'
              '<iframe id="hudframe" title="The workshop bar" style="position:fixed;inset:0;width:100%;height:100%;border:0;display:none;z-index:90;'
              'background:radial-gradient(ellipse at 50% 30%,#3a3228,#141210 75%)" srcdoc="' + html.escape(hud, quote=True) + '"></iframe>'
              '<script>{const pv=document.getElementById("pv"),fr=document.getElementById("hudframe");'
              'pv.addEventListener("click",(e)=>{const b=e.target.closest("[data-pv]");if(!b)return;pv.querySelectorAll("button").forEach((x)=>x.classList.toggle("on",x===b));'
              'const h=b.dataset.pv==="hud";fr.style.display=h?"block":"none";if(h)setTimeout(()=>fr.contentWindow.focus(),50);});'
              'fr.addEventListener("load",()=>{const d=fr.contentDocument;if(!d)return;const n=d.createElement("div");n.style.cssText="position:fixed;left:50%;top:24px;transform:translateX(-50%);font:14px Inter,sans-serif;color:#a7b3a3;background:rgba(0,0,0,.55);padding:8px 14px;border-radius:6px";'
              'n.textContent="Left / Right pick, Up opens or takes out, Down goes back (click here first)";d.body.appendChild(n);});}</script>')
    ledger = ledger.replace('</body>', switch + '</body>')
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(ledger, encoding='utf-8')
    print(f'wrote {out} ({len(ledger) // 1024} KB)')


if __name__ == '__main__':
    main()

/* Vow docs. No dependencies. Highlights code, adds copy buttons, builds the "on this page" list, runs the search
   box over search.json, switches light and dark, opens the menu on small screens and fills the version picker. */
(function () {
  var $ = function (s, el) { return (el || document).querySelector(s); };
  var $$ = function (s, el) { return Array.prototype.slice.call((el || document).querySelectorAll(s)); };
  function esc(s) { return s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;'); }

  /* ---- highlighting: pre.vow is Vow, pre.sh has $ prompts, pre.plain has green pipes ---- */
  var VOW_RE = /(\/\/[^\n]*)|(f?"(?:[^"\\]|\\.)*")|\b(fn|let|var|return|uses|requires|ensures|example|check|struct|union|type|const|invariant|match|if|else|while|for|in|break|continue|import|as|pub|extern|link|framework|arena|par|panic|and|or|not|true|false|mut)\b|\b(i32|i64|u8|u32|u64|f32|f64|bool|str|ptr|List|Map|Io|Alloc|Fs|Proc|Net|Clock|Rand|Par|Ffi|Db|Model|Mcp)\b|\b(\d[\d_]*(?:\.\d+)?(?:i32|i64|u8|u32|u64|f32|f64)?)\b/g;
  function label(pre) {   /* take off a leading <span class="codelabel"> and give its html back */
    var l = $('.codelabel', pre);
    if (l) l.parentNode.removeChild(l);
    return l ? l.outerHTML : '';
  }
  $$('pre.vow').forEach(function (pre) {
    var l = label(pre);
    pre.innerHTML = l + esc(pre.textContent).replace(VOW_RE, function (m, com, str, kw, ty, num) {
      if (com) return '<span class="c">' + com + '</span>';
      if (str) return '<span class="s">' + str + '</span>';
      if (kw) return '<span class="k">' + kw + '</span>';
      if (ty) return '<span class="t">' + ty + '</span>';
      if (num) return '<span class="n">' + num + '</span>';
      return m;
    });
  });
  $$('pre.sh').forEach(function (pre) {
    var l = label(pre);
    pre.innerHTML = l + esc(pre.textContent).split('\n').map(function (s) {
      return s.indexOf('$ ') === 0 ? '<span class="p">$</span>' + s.slice(1) : s.indexOf('# ') === 0 ? '<span class="c">' + s + '</span>' : s;
    }).join('\n');
  });
  $$('pre.plain').forEach(function (pre) {
    var l = label(pre);
    pre.innerHTML = l + esc(pre.textContent).replace(/\|/g, '<span class="o">|</span>');
  });

  /* ---- copy buttons: copy the code without its label or $ prompts ---- */
  function copyText(text, btn) {
    var done = function () { btn.textContent = 'Copied'; btn.classList.add('done');
      setTimeout(function () { btn.textContent = 'Copy'; btn.classList.remove('done'); }, 1400); };
    if (navigator.clipboard) navigator.clipboard.writeText(text).then(done, function () {});
  }
  $$('pre').forEach(function (pre) {
    var b = document.createElement('button');
    b.type = 'button'; b.className = 'copy'; b.textContent = 'Copy';
    b.addEventListener('click', function () {
      var c = pre.cloneNode(true);
      $$('.codelabel, .copy', c).forEach(function (x) { x.remove(); });
      var t = c.textContent;
      if (pre.classList.contains('sh')) t = t.split('\n').filter(function (s) { return s.indexOf('$ ') === 0; })
        .map(function (s) { return s.slice(2); }).join('\n') || c.textContent;
      copyText(t.replace(/\n+$/, ''), b);
    });
    pre.appendChild(b);
  });

  /* ---- tabs: <div class="tabs"> with buttons in .tablist and one .panel each; opens on the reader's OS ---- */
  $$('.tabs').forEach(function (box) {
    var btns = $$('.tablist button', box), panels = $$('.panel', box);
    function show(i) {
      btns.forEach(function (b, j) { b.setAttribute('aria-selected', i === j ? 'true' : 'false'); });
      panels.forEach(function (p, j) { p.hidden = i !== j; });
    }
    var os = /Win/.test(navigator.platform) ? 'windows' : /Mac/.test(navigator.platform) ? 'mac' : 'linux';
    var start = Math.max(0, btns.findIndex(function (b) { return b.dataset.os === os; }));
    btns.forEach(function (b, i) { b.type = 'button'; b.setAttribute('role', 'tab'); b.addEventListener('click', function () { show(i); }); });
    show(start);
  });

  /* ---- theme ---- */
  var themeBtn = $('.themebtn');
  if (themeBtn) themeBtn.addEventListener('click', function () {
    var root = document.documentElement, now = root.dataset.theme ||
      (matchMedia('(prefers-color-scheme: dark)').matches ? 'dark' : 'light');
    root.dataset.theme = now === 'dark' ? 'light' : 'dark';
    try { localStorage.setItem('vow-theme', root.dataset.theme); } catch (e) {}
  });

  /* ---- sidebar on small screens ---- */
  var menuBtn = $('.menubtn');
  if (menuBtn) {
    menuBtn.addEventListener('click', function () {
      var open = document.body.classList.toggle('menu-open');
      menuBtn.setAttribute('aria-expanded', open ? 'true' : 'false');
    });
    $$('.side a').forEach(function (a) { a.addEventListener('click', function () { document.body.classList.remove('menu-open'); }); });
  }

  /* ---- headings: anchor links and the "on this page" list ---- */
  var heads = $$('.doc h2[id], .doc h3[id]').filter(function (h) { return !h.closest('.err, .card'); });
  heads.forEach(function (h) {
    var a = document.createElement('a');
    a.className = 'anchor'; a.href = '#' + h.id; a.textContent = '#'; a.setAttribute('aria-label', 'Link to this section');
    h.appendChild(a);
  });
  var toc = $('.toc');
  if (toc && heads.length > 2) {
    toc.innerHTML = '<h5>On this page</h5>' + heads.map(function (h) {
      var t = h.cloneNode(true); $$('.anchor', t).forEach(function (x) { x.remove(); });
      return '<a class="' + h.tagName.toLowerCase() + '" href="#' + h.id + '">' + esc(t.textContent.trim()) + '</a>';
    }).join('');
    var links = $$('a', toc);
    var spy = function () {
      var y = window.scrollY + 120, cur = 0;
      heads.forEach(function (h, i) { if (h.getBoundingClientRect().top + window.scrollY <= y) cur = i; });
      links.forEach(function (a, i) { a.classList.toggle('on', i === cur); });
    };
    window.addEventListener('scroll', spy, { passive: true }); spy();
  }

  /* ---- copy buttons outside code blocks (the install line) ---- */
  $$('button[data-copy]').forEach(function (b) {
    b.addEventListener('click', function () { copyText(b.dataset.copy, b); });
  });

  /* ---- sections fade in as they scroll into view ---- */
  if ('IntersectionObserver' in window) {
    var io = new IntersectionObserver(function (es) {
      es.forEach(function (e) { if (e.isIntersecting) { e.target.classList.add('in'); io.unobserve(e.target); } });
    }, { rootMargin: '0px 0px -8% 0px' });
    $$('.reveal').forEach(function (el) { io.observe(el); });
  } else { $$('.reveal').forEach(function (el) { el.classList.add('in'); }); }

  /* ---- site root: pages of older versions live under /vX.Y/ ---- */
  var path = location.pathname, vm = path.match(/^(.*\/)(v\d+\.\d+)\/[^\/]*$/);
  var root = vm ? vm[1] : path.replace(/[^\/]*$/, ''), here = vm ? vm[2] : null;
  var base = vm ? root + here + '/' : root, page = path.split('/').pop() || 'index.html';

  /* ---- search over search.json: pages, sections, library functions and error codes ---- */
  var index = null, dlg = null;
  function openSearch() {
    if (!dlg) {
      dlg = document.createElement('dialog');
      dlg.className = 'search';
      dlg.setAttribute('aria-label', 'Search the docs');
      dlg.innerHTML = '<input type="search" placeholder="Search pages, library functions and error codes" aria-label="Search">' +
        '<ul></ul><div class="hint"><span><kbd>&uarr;</kbd> <kbd>&darr;</kbd> to move</span><span><kbd>Enter</kbd> to open</span><span><kbd>Esc</kbd> to close</span></div>';
      document.body.appendChild(dlg);
      var input = $('input', dlg), list = $('ul', dlg), sel = 0;
      var render = function () {
        var q = input.value.trim().toLowerCase();
        if (!index) { list.innerHTML = '<li class="empty">Loading&hellip;</li>'; return; }
        if (!q) { list.innerHTML = '<li class="empty">Try <b>sort_by</b>, <b>http server</b>, <b>E0501</b> or <b>effects</b>.</li>'; return; }
        var words = q.split(/\s+/), hits = [];
        index.forEach(function (e) {
          var t = e.t.toLowerCase(), all = t + ' ' + e.s.toLowerCase(), score = 0;
          for (var i = 0; i < words.length; i++) {
            if (all.indexOf(words[i]) < 0) return;
            var at = t.indexOf(words[i]);
            score += at === 0 ? 0 : at > 0 ? 1 : 3;
          }
          hits.push([score + (e.u.indexOf('#') < 0 ? -1 : 0), e]);
        });
        hits.sort(function (a, b) { return a[0] - b[0]; });
        hits = hits.slice(0, 40); sel = 0;
        list.innerHTML = hits.length ? hits.map(function (h, i) {
          return '<li><a href="' + base + h[1].u + '"' + (i === 0 ? ' class="sel"' : '') + '><span class="t">' + esc(h[1].t) +
            '</span><span class="p">' + esc(h[1].s) + '</span></a></li>';
        }).join('') : '<li class="empty">Nothing matches. Try fewer words.</li>';
      };
      input.addEventListener('input', render);
      input.addEventListener('keydown', function (ev) {
        var as = $$('a', list);
        if (ev.key === 'ArrowDown' || ev.key === 'ArrowUp') {
          ev.preventDefault();
          sel = Math.max(0, Math.min(as.length - 1, sel + (ev.key === 'ArrowDown' ? 1 : -1)));
          as.forEach(function (a, i) { a.classList.toggle('sel', i === sel); });
          if (as[sel]) as[sel].scrollIntoView({ block: 'nearest' });
        } else if (ev.key === 'Enter' && as[sel]) { ev.preventDefault(); dlg.close(); location.href = as[sel].href; }
      });
      list.addEventListener('click', function (ev) { if (ev.target.closest('a')) dlg.close(); });
      dlg.addEventListener('click', function (ev) { if (ev.target === dlg) dlg.close(); });
      fetch(base + 'search.json').then(function (r) { return r.json(); })
        .then(function (j) { index = j; render(); }).catch(function () { index = []; render(); });
      dlg.render = render;
    }
    dlg.showModal();
    $('input', dlg).select(); dlg.render();
  }
  $$('.searchbtn').forEach(function (b) { b.addEventListener('click', openSearch); });
  document.addEventListener('keydown', function (ev) {
    var typing = /INPUT|TEXTAREA|SELECT/.test(document.activeElement.tagName);
    if (!typing && (ev.key === '/' || ((ev.metaKey || ev.ctrlKey) && ev.key === 'k'))) { ev.preventDefault(); openSearch(); }
  });

  /* ---- version picker, from versions.json at the site root ---- */
  var slot = $('.verslot');
  if (slot && window.fetch) fetch(root + 'versions.json').then(function (r) { return r.ok ? r.json() : []; }).then(function (vs) {
    if (!vs.length) return;
    $$('[data-vow-version]').forEach(function (el) { el.textContent = here || vs[0].version; });
    var sel = document.createElement('select');
    sel.className = 'versions'; sel.setAttribute('aria-label', 'Docs version');
    vs.forEach(function (v, i) {
      var o = document.createElement('option');
      o.value = root + v.path + page; o.textContent = v.version + (i === 0 ? ' (latest)' : '');
      if ((here && v.version === here) || (!here && i === 0)) o.selected = true;
      sel.appendChild(o);
    });
    sel.addEventListener('change', function () { location.href = sel.value; });
    slot.appendChild(sel);
  }).catch(function () {});
})();

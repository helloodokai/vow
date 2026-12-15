/* Vow docs: tiny syntax highlighter for <pre class="vow">, shell prompts in
   <pre class="sh"> and green pipes in <pre class="plain">. No dependencies. */
(function () {
  function esc(s) {
    return s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
  }
  var VOW_RE = /(\/\/[^\n]*)|("(?:[^"\\\n]|\\.)*")|\b(fn|let|var|return|uses|requires|ensures|example|struct|union|match|if|else|while|for|in|import|as|pub|extern|link|arena|par|panic|and|or|not|true|false)\b|\b(i32|i64|u8|u32|u64|f32|f64|bool|str|ptr|List|Map)\b/g;
  document.querySelectorAll('pre.vow').forEach(function (pre) {
    var out = esc(pre.textContent).replace(VOW_RE, function (m, com, str, kw, ty) {
      if (com) return '<span class="c">' + com + '</span>';
      if (str) return '<span class="s">' + str + '</span>';
      if (kw)  return '<span class="k">' + kw + '</span>';
      if (ty)  return '<span class="t">' + ty + '</span>';
      return m;
    });
    pre.innerHTML = out;
  });
  document.querySelectorAll('pre.sh').forEach(function (pre) {
    pre.innerHTML = esc(pre.textContent).split('\n').map(function (l) {
      return l.indexOf('$ ') === 0 ? '<span class="p">$</span>' + l.slice(1) : l;
    }).join('\n');
  });
  document.querySelectorAll('pre.plain').forEach(function (pre) {
    pre.innerHTML = esc(pre.textContent).replace(/\|/g, '<span class="o">|</span>');
  });

  /* version picker: versions.json sits at the site root; older versions live under /vX.Y/ */
  (function () {
    var nav = document.querySelector('.navlinks');
    if (!nav || !window.fetch) return;
    var path = location.pathname, m = path.match(/^(.*\/)(v\d+\.\d+)\/[^\/]*$/);
    var root = m ? m[1] : path.replace(/[^\/]*$/, ''), here = m ? m[2] : null, page = path.split('/').pop() || 'index.html';
    fetch(root + 'versions.json').then(function (r) { return r.ok ? r.json() : []; }).then(function (vs) {
      if (!vs.length) return;
      document.querySelectorAll('[data-vow-version]').forEach(function (el) { el.textContent = here || vs[0].version; });
      var sel = document.createElement('select');
      sel.className = 'versions'; sel.setAttribute('aria-label', 'Docs version');
      vs.forEach(function (v, i) {
        var o = document.createElement('option');
        o.value = root + v.path + page; o.textContent = v.version + (i === 0 ? ' (latest)' : '');
        if ((here && v.version === here) || (!here && i === 0)) o.selected = true;
        sel.appendChild(o);
      });
      sel.addEventListener('change', function () { location.href = sel.value; });
      nav.appendChild(sel);
    }).catch(function () {});
  })();
})();

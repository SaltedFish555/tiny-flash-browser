(function () {
  if (window.__macflashInstalled) return;
  window.__macflashInstalled = true;

  var FLASH_MIME = "application/x-shockwave-flash";
  var FLASH_CLSID = "clsid:d27cdb6e-ae6d-11cf-96b8-444553540000";
  var nextInstanceSeq = 1;
  var activeMap = new Map(); // element -> entry
  var idToEntry = new Map(); // instanceId -> entry
  var elIdToEl = new Map();  // domId -> element

  // Cross-origin iframe offset support: parent frames answer child frame rect queries
  var cachedParentFrameOffset = { x: 0, y: 0, clipL: 0, clipT: 0, clipR: 1e9, clipB: 1e9, occluded: false };

  function isElementOccludedByTopPopup(rect) {
    // Only check in top window: detect fixed/high-z-index modals (e.g. 4399 UniLogin popup)
    if (window !== window.top) return false;
    var cx = rect.left + rect.width * 0.5;
    var cy = rect.top + rect.height * 0.5;
    if (cx < 0 || cy < 0 || cx > window.innerWidth || cy > window.innerHeight) return false;
    var topEl = document.elementFromPoint(cx, cy);
    if (!topEl) return false;
    var cur = topEl;
    while (cur && cur !== document.body && cur !== document.documentElement) {
      if (activeMap.has(cur)) return false;
      var cs = window.getComputedStyle(cur);
      if (cs) {
        var pos = cs.position;
        var z = parseInt(cs.zIndex, 10);
        if ((pos === "fixed" || pos === "absolute") && !isNaN(z) && z >= 99) {
          var idCls = ((cur.id || "") + " " + (typeof cur.className === "string" ? cur.className : "")).toLowerCase();
          var r = cur.getBoundingClientRect();
          // Ignore tiny badges/toolbars; match real modal/login/popup overlays
          if (r.width >= 180 && r.height >= 120) {
            if (idCls.indexOf("login") !== -1 || idCls.indexOf("popup") !== -1 ||
                idCls.indexOf("modal") !== -1 || idCls.indexOf("dialog") !== -1 ||
                idCls.indexOf("mask") !== -1 || idCls.indexOf("ucenter") !== -1 ||
                idCls.indexOf("anti") !== -1 || idCls.indexOf("fcm") !== -1 ||
                pos === "fixed" || cur.tagName === "IFRAME") {
              return true;
            }
          }
        }
      }
      cur = cur.parentElement;
    }
    return false;
  }

  window.addEventListener("message", function (ev) {
    var data = ev.data;
    if (!data || typeof data !== "object") return;
    if (data.__macflashQueryFrameRect) {
      // Find which child <iframe> sent this query and report its viewport rect + parent offset
      var frames = document.querySelectorAll("iframe, frame");
      for (var i = 0; i < frames.length; i++) {
        if (frames[i].contentWindow === ev.source) {
          var r = frames[i].getBoundingClientRect();
          var base = getFrameOffsetInTopWindow();
          var absX = base.x + r.left;
          var absY = base.y + r.top;
          var clipL = Math.max(base.clipL, absX);
          var clipT = Math.max(base.clipT, absY);
          var clipR = Math.min(base.clipR, absX + r.width);
          var clipB = Math.min(base.clipB, absY + r.height);
          var occ = base.occluded || isElementOccludedByTopPopup(r);
          try {
            ev.source.postMessage({
              __macflashFrameRectReply: true,
              x: absX, y: absY, clipL: clipL, clipT: clipT, clipR: clipR, clipB: clipB, occluded: occ
            }, "*");
          } catch (e) {}
          break;
        }
      }
    } else if (data.__macflashFrameRectReply) {
      cachedParentFrameOffset = {
        x: data.x || 0, y: data.y || 0,
        clipL: data.clipL || 0, clipT: data.clipT || 0,
        clipR: data.clipR || 1e9, clipB: data.clipB || 1e9,
        occluded: !!data.occluded
      };
      scheduleSync();
    }
  });

  function getFrameOffsetInTopWindow() {
    if (window === window.top) {
      return {
        x: 0, y: 0,
        clipL: 0, clipT: 0,
        clipR: window.innerWidth || document.documentElement.clientWidth || 1e9,
        clipB: window.innerHeight || document.documentElement.clientHeight || 1e9,
        occluded: false
      };
    }
    // Same-origin fast path: walk frameElement up to top
    var ox = 0, oy = 0;
    var clipL = 0, clipT = 0, clipR = 1e9, clipB = 1e9;
    var occ = false;
    try {
      var w = window;
      while (w && w !== w.top) {
        var fe = w.frameElement;
        if (!fe) throw new Error("cross-origin");
        var fr = fe.getBoundingClientRect();
        var parentW = w.parent;
        var pvw = parentW.innerWidth || parentW.document.documentElement.clientWidth || 1e9;
        var pvh = parentW.innerHeight || parentW.document.documentElement.clientHeight || 1e9;
        ox += fr.left;
        oy += fr.top;
        clipL = Math.max(clipL + fr.left, Math.max(0, fr.left));
        clipT = Math.max(clipT + fr.top, Math.max(0, fr.top));
        clipR = Math.min(clipR + fr.left, Math.min(pvw, fr.right));
        clipB = Math.min(clipB + fr.top, Math.min(pvh, fr.bottom));
        var feStyle = parentW.getComputedStyle(fe);
        if (feStyle && (feStyle.display === "none" || feStyle.visibility === "hidden")) {
          occ = true;
        }
        w = parentW;
      }
      return { x: ox, y: oy, clipL: clipL, clipT: clipT, clipR: clipR, clipB: clipB, occluded: occ };
    } catch (e) {
      // Cross-origin fallback: ping parent and use latest cached offset
      try { window.parent.postMessage({ __macflashQueryFrameRect: true }, "*"); } catch (_) {}
      return cachedParentFrameOffset;
    }
  }

  // 1. Spoof navigator.plugins & navigator.mimeTypes so swfobject & legacy detectors see Flash 32.0
  try {
    var fakeMime = {
      type: FLASH_MIME,
      suffixes: "swf",
      description: "Shockwave Flash"
    };
    var fakePlugin = {
      name: "Shockwave Flash",
      filename: "Flash Player.plugin",
      description: "Shockwave Flash 32.0 r0",
      length: 1,
      0: fakeMime,
      item: function (i) { return i === 0 ? fakeMime : null; },
      namedItem: function (n) { return n === FLASH_MIME ? fakeMime : null; }
    };
    fakeMime.enabledPlugin = fakePlugin;

    var origPlugins = Array.prototype.slice.call(navigator.plugins || []);
    if (!origPlugins.some(function (p) { return p && p.name === "Shockwave Flash"; })) {
      var pluginsProxy = origPlugins.concat([fakePlugin]);
      pluginsProxy["Shockwave Flash"] = fakePlugin;
      pluginsProxy.item = function (i) { return pluginsProxy[i] || null; };
      pluginsProxy.namedItem = function (n) { return pluginsProxy[n] || null; };
      pluginsProxy.refresh = function () {};
      Object.defineProperty(navigator, "plugins", { get: function () { return pluginsProxy; }, configurable: true });
    }

    var origMimes = Array.prototype.slice.call(navigator.mimeTypes || []);
    if (!origMimes.some(function (m) { return m && m.type === FLASH_MIME; })) {
      var mimesProxy = origMimes.concat([fakeMime]);
      mimesProxy[FLASH_MIME] = fakeMime;
      mimesProxy.item = function (i) { return mimesProxy[i] || null; };
      mimesProxy.namedItem = function (n) { return mimesProxy[n] || null; };
      Object.defineProperty(navigator, "mimeTypes", { get: function () { return mimesProxy; }, configurable: true });
    }
  } catch (e) {}

  // 2. Variant serialization helpers shared with NPRuntimeBridge
  function encodeVal(v) {
    if (v === undefined) return { t: "void" };
    if (v === null) return { t: "null" };
    var ty = typeof v;
    if (ty === "boolean") return { t: "bool", v: v };
    if (ty === "number") {
      if (Number.isInteger(v) && v >= -2147483648 && v <= 2147483647) {
        return { t: "int", v: v };
      }
      return { t: "double", v: v };
    }
    if (ty === "string") return { t: "string", v: v };
    try { return { t: "string", v: String(v) }; } catch (_) { return { t: "object" }; }
  }

  function decodeVal(obj) {
    if (!obj || typeof obj !== "object") return undefined;
    switch (obj.t) {
      case "void": return undefined;
      case "null": return null;
      case "bool": return !!obj.v;
      case "int": return obj.v | 0;
      case "double": return Number(obj.v);
      case "string": return String(obj.v == null ? "" : obj.v);
      default: return undefined;
    }
  }

  window.__macflashEncode = encodeVal;
  window.__macflashDecode = decodeVal;
  window.__macflashGetEl = function (id) {
    return elIdToEl.get(id) || document.getElementById(id) || (document.getElementsByName(id)[0]) || null;
  };

  var inEvalDepth = 0;
  window.__macflashEvalWrapped = function (script) {
    inEvalDepth++;
    try {
      var res = (0, eval)(script);
      return JSON.stringify({ ok: true, result: encodeVal(res) });
    } catch (e) {
      return JSON.stringify({ ok: false, error: String(e), result: { t: "void" } });
    } finally {
      inEvalDepth--;
    }
  };

  // 3. Synchronous JS -> Flash bridge via WKUIDelegate prompt trampoline
  function invokeFlashSync(instanceId, method, args) {
    var payload = JSON.stringify({
      instanceId: instanceId,
      method: method,
      args: Array.prototype.slice.call(args || []).map(encodeVal)
    });
    var respText = window.prompt("__macflash_rpc__:" + payload);
    var guard = 0;
    while (respText && guard++ < 64) {
      var msg;
      try { msg = JSON.parse(respText); } catch (e) { return undefined; }
      if (msg.trampolineEval !== undefined) {
        var evalOk = true;
        var evalRes = { t: "void" };
        try {
          evalRes = encodeVal((0, eval)(msg.trampolineEval));
        } catch (err) {
          evalOk = false;
        }
        var replyPayload = JSON.stringify({
          callId: msg.callId,
          evalReqId: msg.evalReqId,
          ok: evalOk,
          result: evalRes
        });
        respText = window.prompt("__macflash_rpc_trampoline__:" + replyPayload);
      } else {
        return msg.ok ? decodeVal(msg.result) : undefined;
      }
    }
    return undefined;
  }

  var STANDARD_FLASH_METHODS = [
    "CallFunction", "GetVariable", "SetVariable", "Play", "StopPlay",
    "IsPlaying", "Rewind", "GotoFrame", "TotalFrames", "CurrentFrame",
    "PercentLoaded", "TCallLabel", "TCallFrame", "TGetProperty", "TSetProperty",
    "LoadMovie", "Zoom", "Pan"
  ];

  function escapeXML(s) {
    return String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;").replace(/'/g, "&apos;");
  }

  function toFlashXML(val) {
    if (val === undefined) return "<undefined/>";
    if (val === null) return "<null/>";
    var t = typeof val;
    if (t === "string") return "<string>" + escapeXML(val) + "</string>";
    if (t === "number") return "<number>" + val + "</number>";
    if (t === "boolean") return val ? "<true/>" : "<false/>";
    if (Array.isArray(val)) {
      var arr = "<array>";
      for (var i = 0; i < val.length; i++) arr += '<property id="' + i + '">' + toFlashXML(val[i]) + "</property>";
      return arr + "</array>";
    }
    if (t === "object") {
      var obj = "<object>";
      for (var k in val) {
        if (Object.prototype.hasOwnProperty.call(val, k)) {
          obj += '<property id="' + escapeXML(k) + '">' + toFlashXML(val[k]) + "</property>";
        }
      }
      return obj + "</object>";
    }
    return "<null/>";
  }

  function callExternalInterface(instanceId, methodName, args) {
    var xml = '<invoke name="' + escapeXML(methodName) + '" returntype="javascript"><arguments>';
    for (var i = 0; i < args.length; i++) xml += toFlashXML(args[i]);
    xml += "</arguments></invoke>";
    var raw = invokeFlashSync(instanceId, "CallFunction", [xml]);
    if (typeof raw === "string" && raw.length > 0) {
      try { return (0, eval)("(" + raw + ")"); } catch (e) { return raw; }
    }
    return raw;
  }

  function hasFlashMethodSync(instanceId, name) {
    // Avoid reentrant window.prompt inside WebView2 ExecuteScript (causes Chromium dialog deadlock)
    if (inEvalDepth > 0) return false;
    var resp = window.prompt("__macflash_has__:" + JSON.stringify({ instanceId: instanceId, name: name }));
    return resp === "1";
  }

  function isFrameworkInternalProp(prop) {
    if (prop.length === 0) return true;
    var c0 = prop.charAt(0);
    if (c0 === "_" || c0 === "$") return true;
    if (prop.indexOf("jQuery") === 0 || prop.indexOf("jquery") === 0 || prop.indexOf("sizzle") === 0) return true;
    if (prop === "then" || prop === "toJSON" || prop === "valueOf" || prop === "toString" ||
        prop === "constructor" || prop === "nodeType" || prop === "nodeName" || prop === "tagName" ||
        prop === "length" || prop === "splice" || prop === "window" || prop === "self" ||
        prop === "parent" || prop === "top" || prop === "contentWindow" || prop === "contentDocument" ||
        prop === "ownerDocument" || prop === "parentNode" || prop === "style" || prop === "dataset") {
      return true;
    }
    return false;
  }

  function attachFlashMethods(domEl, instanceId) {
    if (!domEl || domEl.__macflashAttached) return;
    domEl.__macflashAttached = true;
    domEl.__macflashInstanceId = instanceId;
    domEl.__macflashInvoke = function (method) {
      var rest = Array.prototype.slice.call(arguments, 1);
      return invokeFlashSync(instanceId, method, rest);
    };
    STANDARD_FLASH_METHODS.forEach(function (m) {
      try {
        domEl[m] = function () {
          return invokeFlashSync(instanceId, m, arguments);
        };
      } catch (e) {}
    });

    // Browser-standard NPAPI lookup: only expose a dynamic method if the real Flash NPObject
    // confirms hasMethod(prop) === true; return undefined for jQuery/framework expando props!
    try {
      var origProto = Object.getPrototypeOf(domEl);
      var positiveCache = Object.create(null);
      var proxyProto = new Proxy(origProto, {
        get: function (target, prop, receiver) {
          if (typeof prop === "symbol" || prop in target) {
            var val = Reflect.get(target, prop, receiver);
            return typeof val === "function" ? val.bind(receiver) : val;
          }
          if (typeof prop !== "string" || isFrameworkInternalProp(prop)) {
            return undefined;
          }
          if (positiveCache[prop]) {
            return positiveCache[prop];
          }
          if (hasFlashMethodSync(instanceId, prop)) {
            var fn = function () {
              return callExternalInterface(instanceId, prop, arguments);
            };
            positiveCache[prop] = fn;
            return fn;
          }
          return undefined;
        }
      });
      Object.setPrototypeOf(domEl, proxyProto);
    } catch (e) {}
  }

  function postHost(msg) {
    try {
      if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.macflash) {
        window.webkit.messageHandlers.macflash.postMessage(msg);
      } else if (window.chrome && window.chrome.webview && window.chrome.webview.postMessage) {
        window.chrome.webview.postMessage(msg);
      }
    } catch (e) {}
  }

  function getEnvSnapshot(elementId) {
    var loc = window.location || {};
    return {
      href: String(loc.href || ""),
      protocol: String(loc.protocol || ""),
      host: String(loc.host || ""),
      hostname: String(loc.hostname || ""),
      port: String(loc.port || ""),
      pathname: String(loc.pathname || ""),
      search: String(loc.search || ""),
      hash: String(loc.hash || ""),
      title: String(document.title || ""),
      userAgent: String(navigator.userAgent || ""),
      elementId: String(elementId || "")
    };
  }

  function isFlashElement(el) {
    if (!el || el.nodeType !== 1) return false;
    var tag = el.tagName.toUpperCase();
    if (tag !== "EMBED" && tag !== "OBJECT") return false;
    var type = (el.getAttribute("type") || "").toLowerCase();
    var classid = (el.getAttribute("classid") || "").toLowerCase();
    var src = (el.getAttribute("src") || el.getAttribute("data") || "").toLowerCase();
    if (type.indexOf("shockwave-flash") !== -1) return true;
    if (classid === FLASH_CLSID) return true;
    if (src.indexOf(".swf") !== -1) return true;
    if (tag === "OBJECT") {
      var params = el.getElementsByTagName("param");
      for (var i = 0; i < params.length; i++) {
        var n = (params[i].getAttribute("name") || "").toLowerCase();
        var v = (params[i].getAttribute("value") || "").toLowerCase();
        if ((n === "movie" || n === "src") && v.indexOf(".swf") !== -1) return true;
      }
    }
    return false;
  }

  function resolveUrl(raw) {
    if (!raw) return "";
    try { return new URL(raw, document.baseURI).href; } catch (e) { return raw; }
  }

  function collectParams(el, partnerEl) {
    var params = {};
    function readAttrs(node) {
      if (!node || !node.attributes) return;
      for (var i = 0; i < node.attributes.length; i++) {
        var a = node.attributes[i];
        params[a.name] = a.value;
      }
    }
    readAttrs(partnerEl);
    readAttrs(el);
    var paramHost = (el.tagName.toUpperCase() === "OBJECT") ? el : partnerEl;
    if (paramHost) {
      var ps = paramHost.getElementsByTagName("param");
      for (var i = 0; i < ps.length; i++) {
        var pn = ps[i].getAttribute("name");
        var pv = ps[i].getAttribute("value");
        if (pn) params[pn] = pv || "";
      }
    }
    var rawSrc = params.src || params.movie || params.data || params.SRC || params.MOVIE || "";
    var absSrc = resolveUrl(rawSrc);
    if (absSrc) params.src = absSrc;
    params.type = FLASH_MIME;
    return { params: params, srcURL: absSrc };
  }

  function isNodeHiddenByCSS(node) {
    if (!node || node.nodeType !== 1) return false;
    var cs = window.getComputedStyle(node);
    if (!cs) return false;
    return cs.display === "none" || cs.visibility === "hidden";
  }

  function computeRectAndClip(el, partner) {
    var targetBox = el;
    var r = el.getBoundingClientRect();
    if ((r.width <= 0 || r.height <= 0) && partner) {
      var pr = partner.getBoundingClientRect();
      if (pr.width > 0 && pr.height > 0) {
        r = pr;
        targetBox = partner;
      }
    }

    var vw = window.innerWidth || document.documentElement.clientWidth || 1e9;
    var vh = window.innerHeight || document.documentElement.clientHeight || 1e9;
    if (vw <= 0) vw = 1e9;
    if (vh <= 0) vh = 1e9;
    var cl = Math.max(0, r.left);
    var ct = Math.max(0, r.top);
    var cr = Math.min(vw, r.right);
    var cb = Math.min(vh, r.bottom);

    var clipBy = "";
    var p = targetBox.parentElement;
    while (p && p !== document.body && p !== document.documentElement) {
      // Chromium gives <object>/<embed> a UA "overflow: clip" and collapses the broken-plugin <object>
      // wrapper to ~16px, which would clip the real SWF box to 0 height. Never treat them as clippers.
      var ptag = p.tagName ? p.tagName.toUpperCase() : "";
      if (p === partner || ptag === "OBJECT" || ptag === "EMBED") { p = p.parentElement; continue; }
      var cs = window.getComputedStyle(p);
      if (cs) {
        var ox = cs.overflowX;
        var oy = cs.overflowY;
        var clipsX = (ox === "hidden" || ox === "scroll" || ox === "auto" || ox === "clip");
        var clipsY = (oy === "hidden" || oy === "scroll" || oy === "auto" || oy === "clip");
        if (clipsX || clipsY) {
          var parRect = p.getBoundingClientRect();
          if (clipBy.length < 300 && ((clipsY && parRect.height > 0 && (parRect.top > ct || parRect.bottom < cb)) ||
                                      (clipsX && parRect.width > 0 && (parRect.left > cl || parRect.right < cr)))) {
            clipBy += " " + p.tagName + (p.id ? "#" + p.id : "") +
                      (typeof p.className === "string" && p.className ? "." + p.className.split(/\s+/)[0] : "") +
                      "[" + Math.round(parRect.left) + "," + Math.round(parRect.top) + "," +
                      Math.round(parRect.right) + "," + Math.round(parRect.bottom) + "]";
          }
          if (clipsX && parRect.width > 0) {
            cl = Math.max(cl, parRect.left);
            cr = Math.min(cr, parRect.right);
          }
          if (clipsY && parRect.height > 0) {
            ct = Math.max(ct, parRect.top);
            cb = Math.min(cb, parRect.bottom);
          }
        }
      }
      p = p.parentElement;
    }

    var fOff = getFrameOffsetInTopWindow();
    var absX = r.left + fOff.x;
    var absY = r.top + fOff.y;
    var visL = Math.max(cl + fOff.x, fOff.clipL);
    var visT = Math.max(ct + fOff.y, fOff.clipT);
    var visR = Math.min(cr + fOff.x, fOff.clipR);
    var visB = Math.min(cb + fOff.y, fOff.clipB);

    var hiddenByCss = isNodeHiddenByCSS(el) || isNodeHiddenByCSS(partner);
    var occluded = fOff.occluded || isElementOccludedByTopPopup(r);
    var visible = (!hiddenByCss && !occluded &&
                   r.width > 0 && r.height > 0 && visR > visL && visB > visT);
    var dbg = "";
    if (!visible) {
      dbg = "vw=" + vw + " vh=" + vh + " r=(" + Math.round(r.left) + "," + Math.round(r.top) + "," +
            Math.round(r.right) + "," + Math.round(r.bottom) + ") css=" + hiddenByCss + " occ=" + occluded +
            " frameOff=(" + Math.round(fOff.x) + "," + Math.round(fOff.y) + ") clip=" + (clipBy || "-");
    }
    return {
      dbg: dbg,
      x: absX,
      y: absY,
      width: r.width,
      height: r.height,
      visX: visL,
      visY: visT,
      visWidth: Math.max(0, visR - visL),
      visHeight: Math.max(0, visB - visT),
      visible: visible,
      dpr: window.devicePixelRatio || 2.0
    };
  }

  function registerElement(el) {
    if (activeMap.has(el)) return;

    // Avoid duplicate instances for <object><embed></object> pairs
    var partner = null;
    if (el.tagName.toUpperCase() === "OBJECT") {
      var nestedEmbed = el.querySelector("embed");
      if (nestedEmbed && isFlashElement(nestedEmbed)) {
        partner = el;
        el = nestedEmbed;
        if (activeMap.has(el)) {
          activeMap.set(partner, activeMap.get(el));
          return;
        }
      }
    } else if (el.tagName.toUpperCase() === "EMBED") {
      var parentObj = el.closest("object");
      if (parentObj && isFlashElement(parentObj)) {
        partner = parentObj;
        if (activeMap.has(partner)) {
          activeMap.set(el, activeMap.get(partner));
          return;
        }
      }
    }

    var instanceId = "mf_" + (window === window.top ? "t" : "f") + "_" + (nextInstanceSeq++) + "_" + Math.floor(Math.random() * 10000);
    var domId = el.getAttribute("id") || (partner && partner.getAttribute("id")) ||
                el.getAttribute("name") || (partner && partner.getAttribute("name")) || instanceId;
    if (!el.getAttribute("id")) {
      try { el.setAttribute("id", domId); } catch (e) {}
    }
    elIdToEl.set(domId, el);
    if (el.getAttribute("name")) elIdToEl.set(el.getAttribute("name"), el);
    if (partner) {
      if (partner.getAttribute("id")) elIdToEl.set(partner.getAttribute("id"), partner);
      if (partner.getAttribute("name")) elIdToEl.set(partner.getAttribute("name"), partner);
    }

    // Reserve layout box while hiding browser's broken plugin placeholder without touching visibility
    el.style.opacity = "0";
    el.style.pointerEvents = "none";
    if (partner) {
      partner.style.opacity = "0";
      partner.style.pointerEvents = "none";
    }

    var info = collectParams(el, partner);
    if (!info.srcURL) return; // Ignore empty placeholder <object> with no SWF URL yet
    info.params.id = domId;
    if (!info.params.name) info.params.name = domId;

    attachFlashMethods(el, instanceId);
    if (partner) attachFlashMethods(partner, instanceId);

    var entry = {
      instanceId: instanceId,
      domId: domId,
      el: el,
      partner: partner,
      lastGeomKey: ""
    };
    activeMap.set(el, entry);
    if (partner) activeMap.set(partner, entry);
    idToEntry.set(instanceId, entry);

    var geom = computeRectAndClip(el, partner);

    postHost({
      cmd: "create",
      instanceId: instanceId,
      srcURL: info.srcURL,
      pageURL: window.location.href,
      params: info.params,
      env: getEnvSnapshot(domId),
      geom: geom
    });
  }

  function syncAllGeometries() {
    var seen = new Set();
    activeMap.forEach(function (entry) {
      if (seen.has(entry.instanceId)) return;
      seen.add(entry.instanceId);
      var el = entry.el;
      if (!document.contains(el)) {
        postHost({ cmd: "destroy", instanceId: entry.instanceId });
        activeMap.delete(el);
        if (entry.partner) activeMap.delete(entry.partner);
        idToEntry.delete(entry.instanceId);
        return;
      }
      var g = computeRectAndClip(el, entry.partner);
      var key = [
        Math.round(g.x), Math.round(g.y), Math.round(g.width), Math.round(g.height),
        Math.round(g.visX), Math.round(g.visY), Math.round(g.visWidth), Math.round(g.visHeight),
        g.visible ? 1 : 0, g.dpr
      ].join(",");
      if (key !== entry.lastGeomKey) {
        entry.lastGeomKey = key;
        postHost({ cmd: "geometry", instanceId: entry.instanceId, geom: g });
      }
    });
  }

  var rafPending = false;
  function scheduleSync() {
    if (rafPending) return;
    rafPending = true;
    window.requestAnimationFrame(function () {
      rafPending = false;
      syncAllGeometries();
    });
  }

  function scanDOM() {
    var nodes = document.querySelectorAll("embed, object");
    for (var i = 0; i < nodes.length; i++) {
      if (isFlashElement(nodes[i])) {
        registerElement(nodes[i]);
      }
    }
    syncAllGeometries();
  }

  var observersStarted = false;
  function initObservers() {
    if (observersStarted) return;
    observersStarted = true;
    scanDOM();
    try {
      var mo = new MutationObserver(function () { scanDOM(); });
      mo.observe(document.documentElement || document, { childList: true, subtree: true, attributes: true });
    } catch (e) {}
    window.addEventListener("scroll", scheduleSync, true);
    window.addEventListener("resize", scheduleSync, true);
    var hbTick = 0;
    setInterval(function () {
      scanDOM();
      // Windows debug heartbeat: proves page JS is still running (host only logs it with MACFLASH_DEBUG)
      if (window.chrome && window.chrome.webview && (++hbTick % 8) === 0 &&
          (window === window.top || idToEntry.size > 0)) {
        postHost({
          cmd: "hb", instanceId: "hb",
          info: (window === window.top ? "top " : "frame ") + location.host + " t=" + (hbTick / 4) + "s inst=" +
                idToEntry.size + " vp=" + window.innerWidth + "x" + window.innerHeight + " ready=" + document.readyState
        });
      }
    }, 250);
  }

  // Start immediately (do not wait for slow 1.5MB pages to finish DOMContentLoaded)
  initObservers();
  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", scanDOM);
  }
  window.addEventListener("load", scanDOM);
  window.addEventListener("beforeunload", function () {
    idToEntry.forEach(function (entry) {
      postHost({ cmd: "destroy", instanceId: entry.instanceId });
    });
  });
})();

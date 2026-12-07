/* botox off switch, runs before every module ( name sorts first ). tools/sf_pack.py rewrites each module's
   $.CreatePanel / $.Schedule / event registers / .style writes / class, parent, image changes into the Sf* calls below,
   so SfOff() can hand the stock hud back: stock panels home, classes + inline styles + images as they were, own panels gone */
var SfOn = true;
var SfEpoch = (typeof SfEpoch === 'undefined') ? 0 : SfEpoch;

var SfLive = function (p) {
	try {
		return !!(p && p.IsValid());
	} catch (error) {
		return false;
	}
};

var SfKeep = function (list) {
	return (list || []).filter(SfLive);
};

var SfMade = SfKeep(typeof SfMade === 'undefined' ? null : SfMade);
var SfStyled = SfKeep(typeof SfStyled === 'undefined' ? null : SfStyled);
var SfClassed = SfKeep(typeof SfClassed === 'undefined' ? null : SfClassed);
var SfMoved = SfKeep(typeof SfMoved === 'undefined' ? null : SfMoved);
var SfImaged = SfKeep(typeof SfImaged === 'undefined' ? null : SfImaged);
var SfPropped = SfKeep(typeof SfPropped === 'undefined' ? null : SfPropped);
var SfOffHooks = (typeof SfOffHooks === 'undefined') ? [] : SfOffHooks;

var SfStock = function (p) {
	return !!p && !p.SfMine;
};

/* every killfeed row lands in the lists and dies 5 s later: drop dead entries whenever the lists doubled */
var SfCap = 512;
var SfGrow = function () {
	var size = SfMade.length + SfStyled.length + SfClassed.length + SfMoved.length + SfImaged.length + SfPropped.length;
	if (size < SfCap)
		return;
	SfMade = SfKeep(SfMade);
	SfStyled = SfKeep(SfStyled);
	SfClassed = SfKeep(SfClassed);
	SfMoved = SfKeep(SfMoved);
	SfImaged = SfKeep(SfImaged);
	SfPropped = SfKeep(SfPropped);
	SfCap = Math.max(512, 2 * (SfMade.length + SfStyled.length + SfClassed.length + SfMoved.length + SfImaged.length + SfPropped.length));
};

var SfCreate = function () {
	var p = $.CreatePanel.apply($, arguments);
	if (p) {
		p.SfMine = true;
		SfMade.push(p);
		SfGrow();
	}
	return p;
};

/* stale chains die: a callback queued before SfOff ( or before the last off ) never runs */
var SfSchedule = function (delay, callback) {
	var epoch = SfEpoch;
	return $.Schedule(delay, function () {
		if (SfOn && epoch === SfEpoch)
			return callback.apply(this, arguments);
	});
};

var SfUnhandled = function (name, callback) {
	return $.RegisterForUnhandledEvent(name, function () {
		if (SfOn)
			return callback.apply(this, arguments);
	});
};

var SfHandler = function (name, panel, callback) {
	return $.RegisterEventHandler(name, panel, function () {
		if (SfOn)
			return callback.apply(this, arguments);
	});
};

var SfRead = function (p, k) {
	try {
		var v = p.style[k];
		return (typeof v === 'string' && v !== '') ? v : null;
	} catch (error) {
		return null;
	}
};

/* style write on a stock panel: the inline value before our first write is kept ( c++ sets some inline, SetVisible ) */
var SfR = function (p, k) {
	if (!SfOn)
		return {};
	if (SfStock(p)) {
		if (!p.SfK) {
			p.SfK = {};
			p.SfB = {};
			SfStyled.push(p);
			SfGrow();
		}
		if (!(k in p.SfK)) {
			p.SfK[k] = SfRead(p, k);
			/* SfOff clears through the base ( marginTop -> margin ): keep the base's inline value too, stock parts we never wrote */
			var base = SfStyleBase(k);
			if (base !== k && !(base in p.SfB))
				p.SfB[base] = SfRead(p, base);
		}
	}
	return p.style;
};

var SfClassNote = function (p, c) {
	if (!SfStock(p))
		return;
	if (!p.SfC) {
		p.SfC = {};
		SfClassed.push(p);
		SfGrow();
	}
	if (!(c in p.SfC))
		p.SfC[c] = p.BHasClass(c);
};

var SfAddClass = function (p, c) {
	if (!SfOn)
		return;
	SfClassNote(p, c);
	p.AddClass(c);
};

var SfRemoveClass = function (p, c) {
	if (!SfOn)
		return;
	SfClassNote(p, c);
	p.RemoveClass(c);
};

var SfHasClass = function (p, c, on) {
	if (!SfOn)
		return;
	SfClassNote(p, c);
	p.SetHasClass(c, on);
};

var SfHomeNote = function (p) {
	if (!SfStock(p) || p.SfHome)
		return;
	var parent = p.GetParent();
	if (!parent)
		return;
	var home = {parent: parent, prev: null, next: null};
	for (var at = 0, count = parent.GetChildCount(); at < count; ++at) {
		if (parent.GetChild(at) !== p)
			continue;
		home.prev = at > 0 ? parent.GetChild(at - 1) : null;
		home.next = at + 1 < count ? parent.GetChild(at + 1) : null;
		break;
	}
	p.SfHome = home;
	SfMoved.push(p);
	SfGrow();
};

var SfParent = function (p, parent) {
	if (!SfOn)
		return;
	SfHomeNote(p);
	p.SetParent(parent);
};

var SfMove = function (owner, how, p, other) {
	if (!SfOn)
		return;
	SfHomeNote(p);
	owner[how](p, other);
};

/* the stock image is kept again whenever stock changed it since our last write ( weapon slot icon: new gun ) */
var SfImage = function (p, src) {
	if (!SfOn)
		return;
	if (SfStock(p)) {
		var now = '';
		try {
			now = String(p.src || '');
		} catch (error) {
		}
		if (p.SfImg === undefined) {
			SfImaged.push(p);
			SfGrow();
		}
		if (p.SfImg === undefined || (now !== p.SfImgLast && now.indexOf('{hud}') === -1))
			p.SfImg = now;
		p.SfImgLast = src;
	}
	p.SetImage(src);
};

/* label text / html on a stock panel ( weapon select key, win panel lines ): value before our first write kept */
var SfP = function (p, key) {
	if (!SfOn)
		return {};
	if (SfStock(p) && SfLive(p)) {
		if (!p.SfProps) {
			p.SfProps = {};
			SfPropped.push(p);
			SfGrow();
		}
		if (!(key in p.SfProps))
			p.SfProps[key] = p[key];
	}
	return p;
};

/* null on a style ALIAS throws ( csgo 10-04 ): clear through the base property */
var SfStyleBase = function (k) {
	if (/^[xyz]$/.test(k)) return 'position';
	if (/^margin(Left|Top|Bottom|Right)$/.test(k)) return 'margin';
	if (/^padding(Left|Top|Bottom|Right)$/.test(k)) return 'padding';
	if (/^font(Family|Size|Style|Weight)$/.test(k)) return 'font';
	if (/^border(Top|Bottom)(Left|Right)Radius$/.test(k)) return 'borderRadius';
	if (/^border(Top|Right|Bottom|Left)?(Style|Width|Color)?$/.test(k) && k !== 'border') return 'border';
	if (/^background(Size|Position|Repeat)$/.test(k)) return 'backgroundImage';
	if (/^transition(Property|Duration|TimingFunction|Delay)$/.test(k)) return 'transition';
	if (/^animation(Name|Duration|TimingFunction|IterationCount|Direction|Delay|FillMode)$/.test(k)) return 'animation';
	if (/^(horizontal|vertical)Align$/.test(k)) return 'align';
	if (/^uiScale[XYZ]$/.test(k)) return 'uiScale';
	if (/^opacityMaskScroll/.test(k)) return 'opacityMask';
	if (k === 'textShadowFast') return 'textShadow';
	if (k === 'washColorFast') return 'washColor';
	return k;
};

var SfFailed = 0;
var SfTry = function (fn) {
	try {
		fn();
	} catch (error) {
		++SfFailed;
	}
};

var SfOff = function () {
	SfOn = false;
	SfEpoch = SfEpoch + 1;
	SfFailed = 0;

	for (var hook of SfOffHooks)
		SfTry(hook);
	SfOffHooks = [];

	/* stock panels home first: created hosts are deleted below */
	for (var m = SfMoved.length - 1; m >= 0; --m) {
		var moved = SfMoved[m];
		var home = moved.SfHome;
		if (!SfLive(moved) || !home || !SfLive(home.parent))
			continue;
		SfTry(function () {
			if (moved.GetParent() !== home.parent)
				moved.SetParent(home.parent);
			if (SfLive(home.next) && home.next.GetParent() === home.parent)
				home.parent.MoveChildBefore(moved, home.next);
			else if (SfLive(home.prev) && home.prev.GetParent() === home.parent)
				home.parent.MoveChildAfter(moved, home.prev);
		});
	}

	for (var c of SfClassed) {
		if (!SfLive(c) || !c.SfC)
			continue;
		for (var name in c.SfC)
			SfTry(function () {
				c.SetHasClass(name, c.SfC[name]);
			});
	}

	for (var s of SfStyled) {
		if (!SfLive(s) || !s.SfK)
			continue;
		var cleared = {};
		for (var k in s.SfK) {
			var base = SfStyleBase(k);
			if (cleared[base])
				continue;
			cleared[base] = true;
			SfTry(function () {
				s.style[base] = null;
			});
		}
		for (var whole in (s.SfB || {}))
			if (s.SfB[whole] !== null)
				SfTry(function () {
					s.style[whole] = s.SfB[whole];
				});
		for (var kept in s.SfK)
			if (s.SfK[kept] !== null)
				SfTry(function () {
					s.style[kept] = s.SfK[kept];
				});
	}

	for (var i of SfImaged)
		if (SfLive(i) && i.SfImg)
			SfTry(function () {
				i.SetImage(i.SfImg);
			});

	for (var t of SfPropped) {
		if (!SfLive(t) || !t.SfProps)
			continue;
		for (var prop in t.SfProps)
			SfTry(function () {
				t[prop] = t.SfProps[prop];
			});
	}

	for (var made of SfMade) {
		if (!SfLive(made))
			continue;
		var parent = made.GetParent();
		if (parent && parent.SfMine)
			continue;
		SfTry(function () {
			made.DeleteAsync(0);
		});
	}

	/* every module's per panel marks ( stamps, last values ): left set, a later load would skip its first paint.
	   own walk try: GetChild hands back some non-panels, not counted as a failed restore */
	var walk = function (p) {
		if (!p || typeof p.GetChildCount !== 'function')
			return;
		for (var key of SfExpandos)
			if (key in p)
				try {
					delete p[key];
				} catch (error) {
				}
		for (var at = 0, count = p.GetChildCount(); at < count; ++at)
			try {
				walk(p.GetChild(at));
			} catch (error) {
			}
	};
	walk($.GetContextPanel());
	if (typeof ArtPainted !== 'undefined')
		ArtPainted = [];
	if (SfFailed)
		$.Msg('[f_sf] SfOff: ' + SfFailed + ' restores threw ( stock panel may keep a scaleform value )');

	/* load-once loops ( guarded by typeof ), killed by the epoch bump: let the next load start them again */
	DeathNoticeLoop = undefined;
	HudStarted = undefined;

	SfMade = [];
	SfStyled = [];
	SfClassed = [];
	SfMoved = [];
	SfImaged = [];
	SfPropped = [];
};

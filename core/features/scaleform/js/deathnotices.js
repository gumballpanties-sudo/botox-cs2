var HiddenIcons = ['NoScopeIcon', 'ThroughSmokeIcon', 'AttackerBlindIcon', 'Domination', 'AttackerInAir', 'Revenge'];
/* moi huddeathnotice.css: 41px rows, no content padding, 25px names, icons native px nudged down */
var NoticeHeight = '41px';
var NoticeFontSize = '25px';
var NoticeLetterSpacing = '0.2px';
var NoticeTextShadow = '1px 1px 0px #000000';
var NoticeGap = '0px';
var NoticeNameMax = '210px';
var VignetteOpacity = '0.8';
var VignetteHeight = '95%';
var WeaponMax = 61;
var WeaponStockHeight = '24px';
var MoiIconBox = {
	HeadShot: {size: 26, y: 4, left: 7},
	Penetrate: {size: 24, y: 6, left: 7},
	Suicide: {size: 35, y: 2, left: 0},
};
var MoiNameBox = {Attacker: 'paddingLeft', Victim: 'paddingRight'};
var MoiNamePad = {Attacker: '14px', Victim: '10px'};

/* native kf png size clamped to moi max-width / max-height 61 ( overflow shrink keeps aspect ) */
var NoticeWeaponSize = function (file) {
	var key = /^kf_(\w+)\.png$/.exec(file || '');
	var size = (key && typeof KfSize !== 'undefined') ? KfSize[key[1]] : null;
	if (!size)
		return null;
	var scale = Math.min(1, WeaponMax / size[0], WeaponMax / size[1]);
	return {w: Math.round(size[0] * scale), h: Math.round(size[1] * scale)};
};
var NoticeCt = '#6f9ce6';
var NoticeT = '#eabe54';
var KillerArt = {token: 'kfkiller', opacity: '0.65'};
var VictimArt = {token: 'kfvictim', opacity: '0.7'};
var MoiExtraIcons = {HeadShot: 'kfheadshot', Penetrate: 'kfpenetrate'};
var NoticeRoot = null;

/* moi row plates: direct writes, notices die fast ( PaintArt keeps every panel it painted ) */
var NoticePlate = function (border, art) {
	border.style.backgroundColor = '#00000000';
	border.style.backgroundImage = art ? ArtCss(art.token) : 'none';
	border.style.backgroundSize = '100% 100%';
	border.style.backgroundRepeat = 'no-repeat';
	border.style.backgroundImgOpacity = art ? art.opacity : '1.0';
};

var NoticeWeaponName = function (icon) {
	var src = '';
	try {
		src = String(icon.src || '');
	} catch (error) {
		return '';
	}
	if (!src)
		return '';
	var tail = src.substring(src.lastIndexOf('/') + 1);
	tail = tail.replace(/\.(vsvg|vtex|svg|png|vsvg_c|vtex_c)$/i, '');
	return tail;
};

var StyleOneNotice = function (notice, force) {
	var isKiller = notice.BHasClass('DeathNotice_Killer');
	var isVictim = notice.BHasClass('DeathNotice_Victim');
	var marker = isKiller ? 'killer' : (isVictim ? 'victim' : 'neutral');
	if (!force && notice.BHasClass(marker))
		return;
	for (var stale of ['killer', 'victim', 'neutral'])
		notice.RemoveClass(stale);
	notice.AddClass(marker);

	for (var iconId of HiddenIcons) {
		var extraIcon = notice.FindChildTraverse(iconId);
		if (extraIcon)
			extraIcon.style.visibility = 'collapse';
	}

	for (var icon of notice.FindChildrenWithClassTraverse('DeathNoticeIcon')) {
		icon.style.verticalAlign = 'top';
		icon.style.margin = '0px';
		icon.style.uiScale = '100%';
		if (icon.id === 'Weapon') {
			icon.style.transform = 'translateY(6px)';
			icon.style.marginLeft = '1px';
			var wpn = NoticeWeaponName(icon);
			var file = (typeof WpnIconFile === 'function') ? WpnIconFile(wpn) : null;
			if (file && icon.WpnSrc !== file) {
				icon.WpnSrc = file;
				icon.SetImage(ArtUrl(file));
				icon.style.washColor = '#ffffff';
				var size = NoticeWeaponSize(file);
				icon.style.width = size ? size.w + 'px' : null;
				icon.style.height = size ? size.h + 'px' : WeaponStockHeight;
			}
		} else {
			var box = MoiIconBox[icon.id];
			icon.style.width = box ? box.size + 'px' : null;
			icon.style.height = box ? box.size + 'px' : WeaponStockHeight;
			icon.style.transform = 'translateY(' + (box ? box.y : 6) + 'px)';
			if (box)
				icon.style.marginLeft = box.left + 'px';
			var moiIcon = MoiExtraIcons[icon.id];
			if (moiIcon && icon.WpnSrc !== moiIcon) {
				icon.WpnSrc = moiIcon;
				icon.SetImage(ArtUrl(moiIcon));
				icon.style.washColor = '#ffffff';
			}
		}
	}

	for (var label of notice.FindChildrenWithClassTraverse('stratum-bold')) {
		label.style.fontSize = NoticeFontSize;
		label.style.fontWeight = 'bold';
		label.style.letterSpacing = NoticeLetterSpacing;
		label.style.textShadow = NoticeTextShadow;
		label.style.maxWidth = NoticeNameMax;
		label.style.maxHeight = '35px';
		label.style.verticalAlign = 'top';
		label.style.transform = 'translateY(-2px)';
	}

	/* moi #Attacker / #Victim / #AssistParent: 40px box pushed 9px down, names padded off the plate edge */
	for (var nameId of ['Attacker', 'Victim', 'AssistParent']) {
		var name = notice.FindChildTraverse(nameId);
		if (!name)
			continue;
		name.style.height = '40px';
		name.style.transform = 'translateY(9px)';
		if (MoiNameBox[nameId])
			name.style[MoiNameBox[nameId]] = MoiNamePad[nameId];
	}

	for (var content of notice.FindChildrenWithClassTraverse('DeathNoticeContent'))
		content.style.padding = '0px';
	notice.style.height = NoticeHeight;

	for (var t of notice.FindChildrenWithClassTraverse('DeathNoticeTColor'))
		t.style.color = NoticeT;
	for (var ct of notice.FindChildrenWithClassTraverse('DeathNoticeCTColor'))
		ct.style.color = NoticeCt;

	for (var blurred of notice.FindChildrenWithClassTraverse('DeathNoticeBG'))
		blurred.style.visibility = 'collapse';

	for (var vignette of notice.FindChildrenWithClassTraverse('DeathNoticeBGGradient')) {
		vignette.style.visibility = isKiller ? 'collapse' : 'visible';
		vignette.style.opacity = VignetteOpacity;
		vignette.style.height = VignetteHeight;
		vignette.style.verticalAlign = 'center';
	}

	notice.style.marginTop = NoticeGap;

	for (var border of notice.FindChildrenWithClassTraverse('DeathNoticeBGBorder')) {
		border.style.boxShadow = 'inset #00000000 0px 0px 0px 0px;';
		border.style.borderRadius = '0px';
		border.style.border = '0px solid #00000000';
		NoticePlate(border, isKiller ? KillerArt : (isVictim ? VictimArt : null));
	}
};

var StyleDeathNotices = function (force) {
	if (!NoticeRoot)
		NoticeRoot = contextPanel.FindChildTraverse('HudDeathNotice');
	if (!NoticeRoot)
		return;

	for (var notice of NoticeRoot.FindChildrenWithClassTraverse('DeathNotice'))
		StyleOneNotice(notice, force);
};

StyleDeathNotices(true);

if (typeof DeathNoticeLoop === 'undefined') {
	var DeathNoticeLoop = function () {
		try {
			StyleDeathNotices(false);
		} catch (error) {
						NoticeRoot = null;
		}
		$.Schedule(0.2, DeathNoticeLoop);
	};
	$.Schedule(0.2, DeathNoticeLoop);
}

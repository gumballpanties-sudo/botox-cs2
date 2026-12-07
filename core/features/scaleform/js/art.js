var ArtFiles = {
	noticebar: 'notice_bar.png', topleft: 'moi_topleft.png',
	alivect: 'alive_ct.png', alivet: 'alive_t.png', aliveskull: 'alive_skull.png',
	teamct: 'team_ct.png', teamt: 'team_t.png',
	weaponplate: 'moi_weapon_plate.png', ammoplate: 'moi_ammo_plate.png',
	hpplate: 'moi_hp_plate.png', hpredplate: 'moi_hp_red.png', armorplate: 'moi_armor_plate.png',
	hpicon: 'hp_icon.png', armoricon: 'armor_icon.png', helmeticon: 'helmet_icon.png',
	killbadge: 'kill_badge.png', winpanelct: 'win_ct.png', winpanelt: 'win_t.png',
	alerticon: 'moi_alert.png', alertinfo: 'moi_alertinfo.png', alertflash: 'moi_alertflash.png',
	moneyplate: 'moi_money.png', kfheadshot: 'moi_headshot.png', kfpenetrate: 'moi_penetrate.png',
	kfkiller: 'moi_killer.png', kfvictim: 'moi_victim.png',
	yesvote: 'yesvote.png', novote: 'novote.png',
	defuseicon: 'defuse_icon.png', joinplate: 'fade.png',
	gotvct: 'gotv_ct.png', gotvt: 'gotv_t.png',
	killicon: 'kill_icon.png', killiconhs: 'kill_icon_headshot.png',
	killoutline: 'kill_icon_outline.png', winstar: 'wp18_star.png'
};

var WpnIconFiles = {
	ak47: 'wpn_ak47', awp: 'wpn_awp', ssg08: 'wpn_ssg08',
	m4a4: 'wpn_m4a1', m4a1: 'wpn_m4a1',
	m4a1_silencer: 'wpn_m4a1_silencer', m4a1_silencer_off: 'wpn_m4a1_silencer_off',
	deagle: 'wpn_deagle', revolver: 'wpn_deagle',
	usp_silencer: 'wpn_hkp2000', usp_silencer_off: 'wpn_hkp2000',
	hkp2000: 'wpn_hkp2000', p2000: 'wpn_p2000', p250: 'wpn_p2000',
	cz75a: 'wpn_p2000', fiveseven: 'wpn_p2000', tec9: 'wpn_p2000',
	glock: 'wpn_p2000', elite: 'wpn_elite',
	mag7: 'wpn_mag7', sawedoff: 'wpn_mag7', nova: 'wpn_mag7', xm1014: 'wpn_mag7',
	knife: 'wpn_knife', knife_t: 'wpn_knife_t', bayonet: 'wpn_bayonet',
	knife_flip: 'wpn_knife_flip', knife_gut: 'wpn_knife_gut',
	knife_karambit: 'wpn_knife_karambit', knife_m9_bayonet: 'wpn_knife_m9_bayonet',
	knife_tactical: 'wpn_knife_tactical', knife_butterfly: 'wpn_knife_butterfly',
	knife_push: 'wpn_knife_push', knife_survival_bowie: 'wpn_knife_survival_bowie',
	knife_bowie: 'wpn_knife_bowie',
	c4: 'wpn_c4_', planted_c4: 'wpn_c4_',
	flashbang: 'wpn_flashbang2', hegrenade: 'wpn_hegrenade2',
	frag_grenade: 'wpn_frag_grenade2', smokegrenade: 'wpn_smokegrenade2',
	decoy: 'wpn_decoy2', molotov: 'wpn_molotov2', incgrenade: 'wpn_incgrenade2',
	firebomb: 'wpn_firebomb2', tagrenade: 'wpn_flashbang2',
	diversion: 'wpn_decoy2', breachcharge: 'wpn_c4_'
};

var ArtNonce = (typeof ArtNonce === 'undefined' ? 1 : ArtNonce);
var ArtPainted = (typeof ArtPainted === 'undefined' ? [] : ArtPainted);

/* one opacity for every plate ( moi alphachanger.js ): cl_hud_radar_background_alpha, read by settings.js */
var ArtPlateAlpha = function () {
	return (typeof PlateAlphaValue === 'number' && isFinite(PlateAlphaValue)) ? String(PlateAlphaValue) : '1.0';
};

var ArtUrl = function (token) {
	return 'file://{hud}/' + (ArtFiles[token] || token);
};

var ArtCss = function (token) {
	return 'url("' + ArtUrl(token) + '")';
};

var ArtStamp = function (token, extra) {
	return token + '|' + ArtNonce
		+ '|' + ((extra && extra.size) || '')
		+ '|' + ((extra && extra.position) || '')
		+ '|' + ((extra && extra.opacity) || '');
};

var PaintArt = function (panel, token, extra) {
	if (!panel)
		return false;

	var stamp = ArtStamp(token, extra);
	if (panel.ArtStamp === stamp)
		return true;
	panel.ArtStamp = stamp;

	panel.style.backgroundColor = '#00000000';
	panel.style.backgroundImage = ArtCss(token);
	panel.style.backgroundSize = (extra && extra.size) || '100% 100%';
	panel.style.backgroundRepeat = 'no-repeat';
	panel.style.backgroundImgOpacity = (extra && extra.opacity) || '1.0';
	if (extra && extra.position)
		panel.style.backgroundPosition = extra.position;

	var slot = panel.ArtSlot;
	if (typeof slot === 'number' && ArtPainted[slot] && ArtPainted[slot].panel === panel) {
		ArtPainted[slot] = {panel: panel, id: panel.id, token: token, extra: extra};
		return true;
	}
	panel.ArtSlot = ArtPainted.length;
	ArtPainted.push({panel: panel, id: panel.id, token: token, extra: extra});
	return true;
};


var KfIcons = ['ak47', 'armor', 'armor_helmet', 'aug', 'awp', 'bayonet', 'bizon', 'cz75a', 'deagle', 'decoy', 'defuser', 'domination', 'elite', 'famas', 'fiveseven', 'flashbang', 'g3sg1', 'galil', 'galilar', 'glock', 'grenade', 'headshot', 'hegrenade', 'hkp2000', 'incgrenade', 'inferno', 'knife', 'knife_butterfly', 'knife_canis', 'knife_cord', 'knife_css', 'knife_ct', 'knife_default_ct', 'knife_default_t', 'knife_falchion', 'knife_flip', 'knife_gut', 'knife_karambit', 'knife_m9_bayonet', 'knife_push', 'knife_survival_bowie', 'knife_t', 'knife_tactical', 'knife_ursus', 'm249', 'm3', 'm4a1', 'm4a1_s', 'm4a1_silencer', 'm4a1_silencer_off', 'mac10', 'mag7', 'molotov', 'mp5sd', 'mp7', 'mp9', 'negev', 'nova', 'p228', 'p250', 'p90', 'penetrate', 'revenge', 'revolver', 'sawedoff', 'scar17', 'scar20', 'scout', 'sg550', 'sg552', 'sg556', 'smokegrenade', 'ssg08', 'suicide', 'taser', 'tec9', 'tmp', 'ump45', 'usp_silencer', 'usp_silencer_off', 'weapon_ak47', 'weapon_aug', 'weapon_awp', 'xm1014'];
var SelIcons = ['ak47', 'aug', 'awp', 'bayonet', 'bizon', 'c4', 'c4_', 'cz75a', 'deagle', 'decoy', 'elite', 'eq_taser', 'famas', 'firebomb', 'fiveseven', 'flashbang', 'frag_grenade', 'g3sg1', 'galilar', 'glock', 'hegrenade', 'hkp2000', 'incgrenade', 'knife', 'knife_bowie', 'knife_butterfly', 'knife_ct', 'knife_flip', 'knife_gut', 'knife_karambit', 'knife_m9_bayonet', 'knife_push', 'knife_survival_bowie', 'knife_t', 'knife_tactical', 'm249', 'm4a1', 'm4a1_silencer', 'm4a1_silencer_off', 'mac10', 'mag7', 'molotov', 'mp5sd', 'mp7', 'mp9', 'negev', 'nova', 'p2000', 'p250', 'p90', 'revolver', 'sawedoff', 'scar20', 'sg556', 'smokegrenade', 'ssg08', 'tec9', 'ump45', 'usp_silencer', 'usp_silencer_off', 'xm1014'];
var KfAlias = {p2000: 'hkp2000', eq_taser: 'taser', zeus: 'taser', frag_grenade: 'hegrenade', firebomb: 'molotov', knife_bowie: 'knife_survival_bowie'};
var SelAlias = {taser: 'eq_taser', zeus: 'eq_taser', galil: 'galilar', planted_c4: 'c4'};

var WpnKey = function (weaponName) {
	if (!weaponName)
		return null;
	var key = String(weaponName).toLowerCase().replace(/^weapon_/, '').replace(/^item_/, '');
	return /^(kf|sel|wpn)_/.test(key) ? null : key;
};

/* moi icon name for a cs2 weapon: exact, alias, else any knife -> the plain knife */
var WpnPick = function (list, alias, key) {
	if (list.indexOf(key) !== -1)
		return key;
	if (alias[key] && list.indexOf(alias[key]) !== -1)
		return alias[key];
	return /^(knife|bayonet)/.test(key) ? 'knife' : null;
};

var WpnDonorFile = function (key) {
	var token = WpnIconFiles[key];
	return token ? token + '.png' : null;
};

/* killfeed / generic: moi killfeed png, donor wpn_ art for what moi lacks ( c4 ) */
var WpnIconFile = function (weaponName) {
	var key = WpnKey(weaponName);
	if (!key)
		return null;
	var moi = WpnPick(KfIcons, KfAlias, key);
	return moi ? 'kf_' + moi + '.png' : WpnDonorFile(key);
};

var WpnSelectFile = function (weaponName) {
	var key = WpnKey(weaponName);
	if (!key)
		return null;
	var moi = WpnPick(SelIcons, SelAlias, key);
	return moi ? 'sel_' + moi + '.png' : WpnIconFile(weaponName);
};

var PaintWeapon = function (panel, weaponName, extra) {
	var token = WpnIconFile(weaponName);
	if (!token)
		return false;
	return PaintArt(panel, token, extra);
};

var RearmArt = function (why) {
	CompactArt();
	ArtNonce = ArtNonce + 1;
	var kept = [];
	for (var at = 0; at < ArtPainted.length; ++at) {
		var entry = ArtPainted[at];
		try {
			entry.panel.style.backgroundImage = ArtCss(entry.token);
			entry.panel.style.backgroundImgOpacity = (entry.extra && entry.extra.opacity) || '1.0';
			entry.panel.ArtStamp = ArtStamp(entry.token, entry.extra);
			kept.push(entry);
		} catch (error) {
		}
	}
	ArtPainted = kept;
};

var CompactArt = function () {
	var kept = [];
	for (var at = ArtPainted.length - 1; at >= 0; --at) {
		var entry = ArtPainted[at];
		if (!entry || !entry.panel || entry.panel.ArtSeen)
			continue;
		entry.panel.ArtSeen = true;
		kept.push(entry);
	}
	kept.reverse();
	for (var slot = 0; slot < kept.length; ++slot) {
		kept[slot].panel.ArtSeen = false;
		kept[slot].panel.ArtSlot = slot;
	}
	ArtPainted = kept;
};

CompactArt();

if (typeof ArtEvents === 'undefined') {
	var ArtEvents = true;
	$.RegisterForUnhandledEvent('OnRoundStart', function () {
		RearmArt('round start');
	});
} else {
	RearmArt('reload');
}

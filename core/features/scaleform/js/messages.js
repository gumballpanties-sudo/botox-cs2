var Msg = {
	width: 440,
	height: 107,
	nudge: 130,
	raise: 173,
	fade: '0.2s',
	park: -3000,
	bg: 'gradient( linear, 0% 0%, 100% 0%, from( #000000BB ), color-stop( 0.7, #000000BB ), to( #00000000 ) )',

	icon: 108,
	iconLeft: -54,
	iconEdge: -2,
	textLeft: 7,

	alertColor: '#ff5454',
	alertSize: 24,
	textSize: 22,
	textLine: 23,
	textMax: 340,
	textOpacity: '0.9',
	textTop: 9,
	textBottom: 8,

	chatBottom: 54,
	chatBg: '#00000099',

	growTime: '0.07s',
	growDelay: '0.11s',
	flashChance: 0.35,
	flashTime: 0.08,
	alertWords: ['drop', 'picked', 'killed', 'planted'],
};

var MsgOnce = function (panel, marker, write) {
	if (!panel || panel.BHasClass(marker))
		return false;
	panel.AddClass(marker);
	write(panel);
	return true;
};

var MsgAlive = function (panel) {
	try {
		return !!(panel && panel.IsValid());
	} catch (error) {
		return false;
	}
};

var MsgAlertText = function () {
	var text = $.Localize('#UI_Alert');
	return (!text || text.charAt(0) === '#') ? 'ALERT' : text;
};

var MsgSources = [];
for (var MsgFound of contextPanel.FindChildrenWithClassTraverse('hud-hint')) {
	MsgSources.push({
		root: MsgFound,
		label: MsgFound.FindChildTraverse('JsHintLabel'),
		high: MsgFound.BHasClass('high-priority'),
	});
	MsgOnce(MsgFound, 'msg-parked', function (panel) {
		panel.style.y = Msg.park + 'px';
	});
}

MsgSources.sort(function (a, b) {
	return (b.high ? 1 : 0) - (a.high ? 1 : 0);
});

var MsgOldBar = contextPanel.FindChildTraverse('Hint');
if (MsgOldBar)
	MsgOldBar.DeleteAsync(0);

var MsgHost = $.CreatePanel('Panel', contextPanel, 'Hint');
MsgHost.hittest = false;
MsgHost.style.width = Msg.width + 'px';
MsgHost.style.height = Msg.height + 'px';
MsgHost.style.horizontalAlign = 'center';
MsgHost.style.verticalAlign = 'bottom';
MsgHost.style.marginBottom = Msg.raise + 'px';
MsgHost.style.marginLeft = Msg.nudge + 'px';
MsgHost.style.overflow = 'noclip';
MsgHost.style.opacity = '0.0';

/* moi alert.js: the plate grows in behind the hint ( width 0 -> full ), text + icon show at once */
var MsgBg = $.CreatePanel('Panel', MsgHost, 'HintBg');
MsgBg.hittest = false;
MsgBg.style.width = '0px';
MsgBg.style.height = '100%';
MsgBg.style.horizontalAlign = 'left';
MsgBg.style.backgroundColor = Msg.bg;
MsgBg.style.opacity = '0.01';
MsgBg.style.transitionProperty = 'width, opacity';
MsgBg.style.transitionDuration = Msg.growTime + ', ' + Msg.growTime;
MsgBg.style.transitionDelay = Msg.growDelay + ', ' + Msg.growDelay;
MsgBg.style.transitionTimingFunction = 'cubic-bezier(0.42, 0, 0.58, 1)';

var MsgBar = $.CreatePanel('Panel', MsgHost, 'HintRow');
MsgBar.hittest = false;
MsgBar.style.width = '100%';
MsgBar.style.height = '100%';
MsgBar.style.flowChildren = 'right';
MsgBar.style.overflow = 'noclip';

var MsgIcon = $.CreatePanel('Panel', MsgBar, 'HintIcon');
MsgIcon.hittest = false;
MsgIcon.style.width = Msg.icon + 'px';
MsgIcon.style.height = Msg.icon + 'px';
MsgIcon.style.marginLeft = Msg.iconLeft + 'px';
MsgIcon.style.marginTop = Msg.iconEdge + 'px';
MsgIcon.style.marginBottom = Msg.iconEdge + 'px';
MsgIcon.style.verticalAlign = 'center';
PaintArt(MsgIcon, 'alerticon', {size: 'contain'});

var MsgColumn = $.CreatePanel('Panel', MsgBar, 'HintText');
MsgColumn.hittest = false;
MsgColumn.style.flowChildren = 'down';
MsgColumn.style.verticalAlign = 'top';
MsgColumn.style.horizontalAlign = 'left';
MsgColumn.style.height = 'fit-children';
MsgColumn.style.marginLeft = Msg.textLeft + 'px';
MsgColumn.style.paddingTop = Msg.textTop + 'px';
MsgColumn.style.paddingBottom = Msg.textBottom + 'px';

var MsgAlert = $.CreatePanel('Label', MsgColumn, 'HintAlert');
MsgAlert.hittest = false;
MsgAlert.text = MsgAlertText();
MsgAlert.style.color = Msg.alertColor;
MsgAlert.style.fontFamily = 'Stratum2';
MsgAlert.style.fontWeight = 'medium';
MsgAlert.style.fontSize = Msg.alertSize + 'px';
MsgAlert.style.letterSpacing = '0px';
MsgAlert.style.paddingBottom = '1px';
MsgAlert.style.horizontalAlign = 'left';
MsgAlert.style.textAlign = 'left';

var MsgLabel = $.CreatePanel('Label', MsgColumn, 'HintLabel');
MsgLabel.hittest = false;
MsgLabel.style.color = '#ffffff';
MsgLabel.style.opacity = Msg.textOpacity;
MsgLabel.style.fontFamily = 'Stratum2';
MsgLabel.style.fontWeight = 'medium';
MsgLabel.style.fontSize = Msg.textSize + 'px';
MsgLabel.style.lineHeight = Msg.textLine + 'px';
MsgLabel.style.maxWidth = Msg.textMax + 'px';
MsgLabel.style.letterSpacing = '0px';
MsgLabel.style.horizontalAlign = 'left';
MsgLabel.style.textAlign = 'left';

var MsgPlain = function (text) {
	return text.replace(/<br\s*\/?>/gi, '\n').replace(/<[^>]*>/g, '');
};

var MsgWatch = function () {
	for (var at = MsgSources.length - 1; at >= 0; --at) {
		var parked = MsgSources[at];
		if (!MsgAlive(parked.root)) {
			MsgSources.splice(at, 1);
			continue;
		}
		try {
			MsgOnce(parked.root, 'msg-parked', function (panel) {
				panel.style.y = Msg.park + 'px';
			});
		} catch (error) {
		}
	}

	if (!MsgSources.length) {
		for (var fresh of contextPanel.FindChildrenWithClassTraverse('hud-hint')) {
			var freshLabel = null;
			var freshHigh = false;
			try {
				freshLabel = fresh.FindChildTraverse('JsHintLabel');
				freshHigh = fresh.BHasClass('high-priority');
			} catch (error) {
				continue;
			}
			try {
				fresh.style.y = Msg.park + 'px';
				fresh.AddClass('msg-parked');
			} catch (error) {
			}
			MsgSources.push({root: fresh, label: freshLabel, high: freshHigh});
		}
		MsgSources.sort(function (a, b) {
			return (b.high ? 1 : 0) - (a.high ? 1 : 0);
		});
	}

	var live = null;
	var text = '';
	for (var src of MsgSources) {
		if (!MsgAlive(src.root))
			continue;
		var visible = false;
		try {
			visible = src.root.BHasClass('hud-hint--visible');
		} catch (error) {
			continue;
		}
		if (!visible)
			continue;

		var found = '';
		try {
			found = (src.label && src.label.text) || '';
		} catch (error) {
			found = '';
		}
		if (!found)
			continue;
		live = src;
		text = MsgPlain(found);
		break;
	}

	var shown = live ? 1 : 0;
	var edge = MsgHost.Shown !== shown;
	if (edge) {
		MsgHost.Shown = shown;
		MsgHost.style.opacity = shown ? '1.0' : '0.0';
		if (shown) {
			/* csgo probe 09-30: a grow started the frame the hint appears tweens from a 0 layout and snaps. one frame later */
			$.Schedule(0.001, function () {
				if (MsgHost.Shown !== 1 || !MsgAlive(MsgBg))
					return;
				MsgBg.style.width = Msg.width + 'px';
				MsgBg.style.opacity = '1.0';
			});
		} else {
			MsgBg.style.width = '0px';
			MsgBg.style.opacity = '0.01';
		}
	}
	if (!live)
		return;

	if (MsgLabel.Text !== text) {
		MsgLabel.Text = text;
		MsgLabel.text = text;
	}
	MsgDressIcon(text, edge);
};

/* moi alert.js: alert icon + ALERT label for drop / pickup / kill / plant hints, info icon otherwise, 35% short flash on show */
var MsgDressIcon = function (text, edge) {
	var lower = text.toLowerCase();
	var alert = false;
	for (var word of Msg.alertWords)
		if (lower.indexOf(word) !== -1)
			alert = true;
	var token = alert ? 'alerticon' : 'alertinfo';
	if (alert !== MsgIcon.Alert || edge) {
		MsgIcon.Alert = alert;
		MsgAlert.style.visibility = alert ? 'visible' : 'collapse';
	}
	if (edge && Math.random() < Msg.flashChance) {
		MsgIcon.Flash = (MsgIcon.Flash || 0) + 1;
		var mine = MsgIcon.Flash;
		PaintArt(MsgIcon, 'alertflash', {size: 'contain'});
		$.Schedule(Msg.flashTime, function () {
			if (MsgIcon.Flash !== mine || !MsgAlive(MsgIcon))
				return;
			MsgIcon.Flash = 0;
			PaintArt(MsgIcon, MsgIcon.Alert ? 'alerticon' : 'alertinfo', {size: 'contain'});
		});
	} else if (!MsgIcon.Flash) {
		PaintArt(MsgIcon, token, {size: 'contain'});
	}
};

var MsgRadioDress = function () {
	var root = contextPanel.FindChildTraverse('HudRadio');
	if (!root)
		return;
	MsgOnce(root.FindChildTraverse('RadioPanelBG'), 'msg-radio-bg', function (panel) {
		panel.style.width = '100%';
		panel.style.height = '100%';
		panel.style.backgroundColor = '#000000';
		panel.style.opacity = '0.45';
	});
	MsgOnce(root.FindChildTraverse('RadioPanel'), 'msg-radio-box', function (panel) {
		panel.style.fontFamily = 'Stratum2';
		panel.style.fontWeight = 'normal';
		panel.style.backgroundColor = '#000000b3';
		panel.style.paddingBottom = '12px';
		panel.style.margin = '8px';
	});
	for (var opts of root.FindChildrenWithClassTraverse('RadioTextOptions'))
		MsgOnce(opts, 'msg-radio-opt', function (panel) {
			panel.style.fontSize = '18px';
			panel.style.color = '#CCCCCC';
			panel.style.margin = '0px 0px 0px 12px';
		});
};

var MsgRadioHeads = function () {
	var root = contextPanel.FindChildTraverse('HudRadio');
	if (!root)
		return;
	for (var head of root.FindChildrenWithClassTraverse('RadioTextHeading'))
		MsgOnce(head, 'msg-radio-head', function (panel) {
			panel.style.fontWeight = 'bold';
			panel.style.fontSize = '24px';
			panel.style.color = '#999999';
			panel.style.textTransform = 'uppercase';
			panel.style.letterSpacing = '0.5px';
			panel.style.textShadow = '1px 1px 1px 1.0 #000000';
		});
};

var MsgGeneration = (typeof MsgGeneration === 'undefined' ? 0 : MsgGeneration) + 1;

var MsgTick = function (generation) {
	if (generation !== MsgGeneration)
		return;
	try {
		MsgWatch();
	} catch (error) {
			}
	try {
		MsgRadioHeads();
	} catch (error) {
			}
	try {
		MsgRadioDress();
	} catch (error) {
			}
	$.Schedule(0.1, function () {
		MsgTick(generation);
	});
};

$.Schedule(0.1, (function (generation) {
	return function () {
		MsgTick(generation);
	};
})(MsgGeneration));

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// Who is on other people's pages to show advertisements, or to see who goes where. Nothing is fetched from these for a page of someone
// else's when "Block ads and trackers" is on; a link to one still opens. A name stands for all that ends in it: "doubleclick.net" for
// "ad.nz.doubleclick.net" too. In order, as they are looked for by halves
#include "front.h"
#include <string.h>
#include <strings.h>

static const char *const ads[] = {
	"2mdn.net", "33across.com", "360yield.com", "3lift.com", "a-ads.com", "a.omappapi.com", "aaxads.com", "acuityplatform.com", "ad-delivery.net",
	"ad-score.com", "ad.gt", "ad4m.at", "adcolony.com", "addthis.com", "addtoany.com", "adform.net", "adgrx.com", "adhese.com", "adition.com",
	"adkernel.com", "adloox.com", "adlooxtracking.com", "admanmedia.com", "admaven.com", "admicro.vn", "adnuntius.com", "adnxs-simple.com", "adnxs.com",
	"adobedtm.com", "adotmob.com", "adpushup.com", "adroll.com", "ads-twitter.com", "ads.google.com", "ads.linkedin.com", "ads.stickyadstv.com",
	"ads.yahoo.com", "adsafeprotected.com", "adservice.google.co.nz", "adservice.google.com", "adskeeper.com", "adsrvr.org", "adsterra.com",
	"adsymptotic.com", "adtdp.com", "adtech.de", "adtechus.com", "adtelligent.com", "adthrive.com", "adxcel-ec2.com", "adyoulike.com", "agkn.com",
	"amazon-adsystem.com", "an.facebook.com", "analytics.google.com", "analytics.tiktok.com", "analytics.twitter.com", "analytics.yahoo.com",
	"aniview.com", "api.amplitude.com", "app-measurement.com", "appboycdn.com", "appsflyer.com", "atdmt.com", "atemda.com", "atwola.com", "audrte.com",
	"bat.bing.com", "bidr.io", "bidswitch.net", "bidtellect.com", "blismedia.com", "blueconic.net", "bluekai.com", "bounceexchange.com", "branch.io",
	"brand-display.com", "browsiprod.com", "btloader.com", "carbonads.com", "carbonads.net", "casalemedia.com", "cdn.amplitude.com",
	"cdn.optimizely.com", "cdn.segment.com", "chartbeat.com", "chartbeat.net", "clarity.ms", "clevertap-prod.com", "clickagy.com", "clickcease.com",
	"clicktale.net", "cnzz.com", "connexity.net", "contextweb.com", "conversantmedia.com", "convertexperiments.com", "cpmstar.com", "cpx.to",
	"crazyegg.com", "criteo.com", "criteo.net", "crsspxl.com", "crwdcntrl.net", "ct.pinterest.com", "ctnsnet.com", "cxense.com",
	"datadoghq-browser-agent.com", "dcmn.com", "deepintent.com", "demdex.net", "districtm.io", "dotomi.com", "doubleclick.net", "doubleverify.com",
	"dtscout.com", "dwin1.com", "dynamicyield.com", "e-planning.net", "emxdgt.com", "ensighten.com", "eskimi.com", "eum-appdynamics.com",
	"everesttech.net", "exelator.com", "exoclick.com", "exosrv.com", "exponential.com", "eyeota.net", "ezodn.com", "ezoic.net", "facebook.net",
	"fastclick.net", "flashtalking.com", "fout.jp", "freewheel.tv", "fullstory.com", "fwmrm.net", "gammaplatform.com", "gemius.pl", "getclicky.com",
	"go-mpulse.net", "google-analytics.com", "googleadservices.com", "googleoptimize.com", "googlesyndication.com", "googletagmanager.com",
	"googletagservices.com", "gumgum.com", "heapanalytics.com", "histats.com", "hotjar.com", "hotjar.io", "hs-analytics.net", "hs-banner.com",
	"hsadspixel.net", "hybrid.ai", "id5-sync.com", "imrworldwide.com", "indexww.com", "infolinks.com", "inmobi.com", "innovid.com", "inspectlet.com",
	"intentiq.com", "ioam.de", "ipredictive.com", "jivox.com", "js-agent.newrelic.com", "juicyads.com", "justpremium.com", "kargo.com",
	"kissmetrics.com", "kochava.com", "krxd.net", "liadm.com", "ligadx.com", "lijit.com", "linksynergy.com", "liveintent.com", "lkqd.net",
	"logx.optimizely.com", "loopme.me", "luckyorange.com", "mathtag.com", "matomo.cloud", "mc.yandex.ru", "media.net", "mediaiqdigital.com",
	"mediavine.com", "mfadsrvr.com", "mgid.com", "mixpanel.com", "ml314.com", "moatads.com", "moengage.com", "mookie1.com", "mouseflow.com",
	"mxpnl.com", "myvisualiq.net", "narrative.io", "nativo.com", "navdmp.com", "neodatagroup.com", "netmng.com", "nexac.com", "nr-data.net", "ntv.io",
	"nuggad.net", "omnitagjs.com", "omtrdc.net", "onesignal.com", "onetag-sys.com", "openx.net", "outbrain.com", "outbrainimg.com", "owneriq.net",
	"parsely.com", "pbstck.com", "perfectaudience.com", "permutive.app", "permutive.com", "piano.io", "pingdom.net", "pippio.com", "piwik.pro",
	"pixel.facebook.com", "pixel.wp.com", "popads.net", "popcash.net", "postrelease.com", "powerlinks.com", "propellerads.com", "proper.io",
	"pubmatic.com", "pubmine.com", "pushengage.com", "quantcount.com", "quantserve.com", "realsrv.com", "reson8.com", "resonate.com", "retargetly.com",
	"revcontent.com", "rfihub.com", "richaudience.com", "rlcdn.com", "rmtag.com", "rqtrk.eu", "rtbhouse.com", "rtmark.net", "rubiconproject.com",
	"rudderlabs.com", "sail-horizon.com", "samplicio.us", "sc-static.net", "scorecardresearch.com", "seedtag.com", "segment.io", "semasio.net",
	"serving-sys.com", "sharethis.com", "sharethrough.com", "simpli.fi", "sitescout.com", "skimresources.com", "smaato.net", "smartadserver.com",
	"smartclip.net", "smartlook.com", "snigelweb.com", "sonobi.com", "sovrn.com", "spotx.tv", "spotxchange.com", "springserve.com", "stackadapt.com",
	"statcounter.com", "stats.wp.com", "taboola.com", "tapad.com", "teads.tv", "technoratimedia.com", "tr.snapchat.com", "tremorhub.com",
	"tribalfusion.com", "triplelift.com", "truoptik.com", "tsyndicate.com", "turn.com", "tynt.com", "undertone.com", "unrulymedia.com",
	"valueclick.com", "veinteractive.com", "viglink.com", "vungle.com", "w55c.net", "weborama.fr", "webtrends.com", "yieldlab.net", "yieldlove.com",
	"yieldmo.com", "zedo.com", "zemanta.com", "zeotap.com", "zergnet.com", "zqtk.net",
};

bool ads_from(const char *host)
{
	for (const char *h = host; h && *h; h = strchr(h, '.'), h = h ? h + 1 : NULL) {
		int a = 0, b = (int)(sizeof(ads) / sizeof(ads[0])) - 1;
		while (a <= b) {
			const int m = (a + b) / 2, c = strcasecmp(h, ads[m]);
			if (!c)
				return true;
			if (c < 0)
				b = m - 1;
			else
				a = m + 1;
		}
	}
	return false;
}

#ifndef WEB_ALONE
bool ads_in_order(void)		// (for the tests)
{
	for (size_t i = 1; i < sizeof(ads) / sizeof(ads[0]); i++)
		if (strcasecmp(ads[i - 1], ads[i]) >= 0)
			return false;
	return true;
}
#endif

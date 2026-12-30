// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The browser's network on a computer, for the simulator: a few made-up sites with a page each for what pages do, and what happens on
// the way to them. (The real one is tried out in test_webnet.c.) WEBMAP=<file>: pages from files besides, a line each: address, file
#include "p4/webnet.h"
#include "p4/wifi.h"
#include "hw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <strings.h>

extern uint32_t sim_ms;
int sim_web_asks, sim_web_late = 60;	// how often something was asked for; how long the first of an answer takes, ms
char sim_web_last[1200], sim_web_head[4000], sim_web_body[2000];	// the last page that was asked for, what went along, and what was posted
bool sim_web_excused, sim_web_near;
static bool on, by_hand_near;

typedef struct { const char *url, *type, *text; } page_t;
#define HEAD "<!DOCTYPE html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width'>"
static const char *const words = "The boat left at first light and was back before the wind got up. ";
static const page_t pages[] = {
	{ "https://paper.test/", "text/html",
	  HEAD "<title>The Waikato Paper \xE2\x80\x93 Tuakau to T\xC4\x81kaka</title><style>body{margin:0;font-family:sans-serif;color:#222}header{position:fixed;top:0;left:0;right:0;"
	  "background:#0b4a6f;color:#fff;padding:14px 16px;font-weight:bold}main{padding:70px 16px 20px}h1{font-size:26px;line-height:1.2}article{border-bottom:1px solid #ccc;padding:12px 0}"
	  "a{color:#0b4a6f}.pic{height:120px;background:linear-gradient(#7fb6d9,#dcebf3 60%,#5b7f4b 61%)}nav{display:flex;gap:16px}nav a{color:#fff;text-decoration:none}"
	  "@media(prefers-color-scheme:dark){body{background:#181818;color:#ddd}a{color:#8cc8ee}}</style>"
	  "<header><nav><a href='/'>News</a><a href='/sport'>Sport</a><a href='/weather'>Weather</a></nav></header><main><h1>Whitebait run early on the Waikato</h1><div class=pic></div>"
	  "<p>Fishers at the river mouth say that it is the best start to the season in ten years.</p>%W<article><h2><a href='/two'>Bridge at Ng\xC4\x81ruaw\xC4\x81hia to close for a week</a></h2>"
	  "<p>Traffic goes by the old road.</p></article><article><h2><a href='https://other.test/' target=_blank>Radio hams talk to the space station</a></h2><p>A school asked twelve questions.</p>"
	  "</article><article><h2><a href='#foot'>To the end of this page</a></h2>%W</article>%W%W%W%W%W%W<p id=foot>The end. <a href='/two'>Another page</a></p></main>" },
	{ "https://paper.test/two", "text/html", HEAD "<title>Bridge to close</title><body style='font-family:sans-serif'><h1>Bridge to close for a week</h1><p>Another page. <a href='/'>Back to the news</a></p>%W%W" },
	{ "https://other.test/", "text/html", HEAD "<title>Other site</title><h1>Other site</h1><p>One that wanted a tab of its own.</p>" },
	{ "http://plain.test/", "text/html", HEAD "<title>Plain</title><h1>Not private</h1><p>This one is only to be had by HTTP.</p>" },
	{ "https://form.test/", "text/html",
	  HEAD "<title>Sign in</title><style>body{font-family:sans-serif;margin:16px}input,select,textarea{display:block;width:100%;box-sizing:border-box;margin:6px 0 16px;padding:10px;font-size:16px}"
	  "input[type=checkbox]{display:inline;width:auto}</style><h1>Join the club</h1><form method=post action='/got'><label>Callsign<input name=call></label><label>Password<input type=password name=word></label>"
	  "<label>Branch<select name=branch><option>Hamilton<option selected>Auckland<option>Tauranga<option>Whangarei</select></label><label>Bands<select name=band multiple size=4><option>80 m<option selected>40 m"
	  "<option>20 m<option>2 m</select></label><label>A word about you<textarea name=about rows=3></textarea></label><p><label><input type=checkbox name=news value=1> Send me the news</label></p>"
	  "<button>Join</button></form>" },
	{ "https://form.test/got", "text/html", HEAD "<title>Welcome</title><h1>Welcome</h1><p>It has come.</p>" },
	{ "https://popup.test/", "text/html",
	  HEAD "<title>With a wall in front</title><style>body{font-family:sans-serif;margin:16px}.wall{position:fixed;left:0;top:0;width:100%;height:100%;background:rgba(0,0,0,.6);z-index:9}"
	  ".box{position:fixed;left:10%;top:30%;width:80%;background:#fff;padding:20px;z-index:10;box-sizing:border-box}</style><h1>A page</h1>%W%W%W%W<div class=wall></div>"
	  "<div class=box><h2>We value your privacy</h2><p>May we tell 814 others what you read?</p><button>Yes</button></div>" },
	{ "https://wide.test/", "text/html",
	  HEAD "<title>Wide</title><style>body{font-family:sans-serif;margin:16px}.in{overflow:auto;border:1px solid #888;height:200px}table{border-collapse:collapse}td{border:1px solid #888;padding:6px 14px;white-space:nowrap}</style>"
	  "<h1>What is wide</h1><div class=in><table><tr><td>Mount Pirongia repeater<td>146.625 MHz<td>minus 600 kHz<td>no tone<td>959 m<tr><td>Te Aroha<td>147.000 MHz<td>plus 600 kHz<td>no tone<td>952 m"
	  "<tr><td>Maungakawa<td>145.325 MHz<td>minus 600 kHz<td>no tone<td>495 m<tr><td>1<tr><td>2<tr><td>3<tr><td>4<tr><td>5<tr><td>6<tr><td>7<tr><td>8<tr><td>9<tr><td>The last</table></div>%W%W<div style='width:900px;background:#def'>"
	  "This part is wider than the screen, and the page can be moved sideways to see its end, which is here</div>%W%W%W%W" },
	{ "https://files.test/", "text/html",
	  HEAD "<title>Files</title><body style='font-family:sans-serif;line-height:3'><p><a href='/manual.pdf'>The manual</a></p><p><a href='mailto:club@files.test?subject=Hello'>Write to us</a></p>"
	  "<p><a href='tel:+6471234567'>Ring us</a></p><p><a href='geo:-37.6690,175.1450'>Where we are</a></p>" },
	{ "https://files.test/manual.pdf", "application/pdf", "%PDF-1.4 a manual" },
	{ "http://192.168.1.1/", "text/html", HEAD "<title>Router</title><h1>Router</h1><p>The one in the hall.</p>" },
	{ "https://html.duckduckgo.com/html/?q=whitebait+%26+chips", "text/html", HEAD "<title>whitebait &amp; chips</title><h1>Looked for</h1><p><a href='https://paper.test/'>The Waikato Paper</a></p>" },
	{ "https://poison.test/", "text/html", HEAD "<title>Poison</title><h1>Poison</h1>" },
};

typedef struct {
	int id;
	uint32_t due;
	int status, fault;
	const char *type;
	char *text, *to, *lines;
	size_t n, at;
	bool told, hangs;
	const char *why;
} job_t;
static job_t jobs[12];

static char *filled(const char *t, size_t *n)	// %W: a hundred words
{
	size_t room = strlen(t) + 1, k = 0;
	for (const char *p = t; (p = strstr(p, "%W")) != NULL; p += 2)
		room += strlen(words) * 12 + 20;
	char *b = malloc(room);
	while (*t) {
		if (t[0] == '%' && t[1] == 'W') {
			k += (size_t)sprintf(b + k, "<p>");
			for (int i = 0; i < 12; i++)
				k += (size_t)sprintf(b + k, "%s", words);
			k += (size_t)sprintf(b + k, "</p>");
			t += 2;
		} else {
			b[k++] = *t++;
		}
	}
	b[k] = 0;
	*n = k;
	return b;
}
static char *from_file(const char *url, size_t *n)
{
	const char *const map = getenv("WEBMAP");
	FILE *f = map ? fopen(map, "r") : NULL;
	char l[1600], *b = NULL;
	while (f && !b && fgets(l, sizeof(l), f)) {
		char *p = strchr(l, ' ');
		if (!p)
			continue;
		*p++ = 0;
		p[strcspn(p, " \n")] = 0;
		if (strcmp(l, url))
			continue;
		FILE *g = fopen(p, "rb");
		if (g && fseek(g, 0, SEEK_END) == 0) {
			const long k = ftell(g);
			rewind(g);
			b = malloc((size_t)k + 1);
			*n = fread(b, 1, (size_t)k, g);
			b[*n] = 0;
		}
		if (g)
			fclose(g);
	}
	if (f)
		fclose(f);
	return b;
}
static const char *type_of(const char *url)
{
	const size_t k = strcspn(url, "?#");
	const char *e = url + k;
	while (e > url && *e != '.' && *e != '/')
		e--;
	return !strncmp(e, ".css", 4) ? "text/css" : !strncmp(e, ".png", 4) ? "image/png" : !strncmp(e, ".jpg", 4) ? "image/jpeg" : !strncmp(e, ".svg", 4) ? "image/svg+xml" :
	       !strncmp(e, ".webp", 5) ? "image/webp" : !strncmp(e, ".js", 3) ? "text/javascript" : "text/html";
}

void webnet_start(const char *agent) { (void)agent; on = true; }
static void job_end(job_t *j)
{
	free(j->text);
	free(j->to);
	free(j->lines);
	memset(j, 0, sizeof(*j));
}
static void save_cut(void);
void webnet_leave(void)
{
	for (int i = 0; i < 12; i++)
		job_end(&jobs[i]);
	sim_web_excused = sim_web_near = by_hand_near = false;
}
void webnet_stop(void)
{
	on = false;
	save_cut();
	webnet_leave();
}
int webnet_ask(const web_ask_t *a)
{
	static int ids;
	job_t *j = NULL;
	for (int i = 0; i < 12 && !j; i++)
		j = jobs[i].id ? NULL : &jobs[i];
	if (!on || !j)
		return 0;
	sim_web_asks++;
	*j = (job_t){ .id = ++ids, .due = sim_ms + (uint32_t)sim_web_late, .status = 200 };
	if (a->what == WEB_FOR_PAGE) {
		snprintf(sim_web_last, sizeof(sim_web_last), "%s", a->url);
		snprintf(sim_web_head, sizeof(sim_web_head), "%s", a->head);
		snprintf(sim_web_body, sizeof(sim_web_body), "%.*s", (int)a->body_n, a->body ? (const char *)a->body : "");
	}
	char url[1200];
	snprintf(url, sizeof(url), "%s", a->url);
	url[strcspn(url, "#")] = 0;
	j->text = from_file(url, &j->n);
	j->type = type_of(url);
	for (size_t i = 0; !j->text && i < sizeof(pages) / sizeof(pages[0]); i++)
		if (!strcmp(pages[i].url, url)) {
			j->text = filled(pages[i].text, &j->n);
			j->type = pages[i].type;
		}
	if (!net_up()) {
		j->fault = WEB_NO_NET;
		j->why = "The P4 isn't on a Wi-Fi network.";
	} else if (strstr(url, "//hang.test")) {
		j->hangs = true;
	} else if (strstr(url, "//old.test") && !sim_web_excused) {
		j->fault = WEB_BAD_CERT;
		j->why = "Its certificate ran out on 1 June 2025. By this P4's clock it is 28 December 2026.";
	} else if (strstr(url, "//old.test")) {
		job_end(j);
		*j = (job_t){ .id = ids, .due = sim_ms, .status = 200, .type = "text/html", .text = strdup("<title>Old</title><h1>Old but good</h1>"), .n = 39 };
	} else if (strstr(url, "//192.168.") && !by_hand_near) {
		j->fault = WEB_BLOCKED;
		j->why = "It is in the network that the P4 is on itself, and a page from outside asked for it.";
		sim_web_near = true;
	} else if (strstr(url, "//gone.test")) {
		j->fault = WEB_NO_HOST;
		j->why = "gone.test can't be found.";
	} else if (!j->text && !strncmp(url, "http://", 7) && a->what == WEB_FOR_PAGE) {	// (HTTPS is tried first)
		j->to = malloc(strlen(url) + 8);
		sprintf(j->to, "https://%s", url + 7);
		j->status = 307;
	} else if (!j->text) {
		j->status = 404;
	}
	return j->id;
}
static job_t *job_of(int id)
{
	for (int i = 0; id && i < 12; i++)
		if (jobs[i].id == id)
			return &jobs[i];
	return NULL;
}
int webnet_got(int id, web_got_t *g)
{
	job_t *j = job_of(id);
	memset(g, 0, sizeof(*g));
	if (!j) {
		g->fault = WEB_BROKEN;
		return WEB_FAILED;
	}
	if (j->hangs || (int32_t)(sim_ms - j->due) < 0)
		return WEB_WAIT;
	if (j->fault) {
		g->fault = j->fault;
		g->why = j->why;
		return WEB_FAILED;
	}
	if (!j->told) {
		j->told = true;
		j->lines = calloc(1, 1400);
		const int k = sprintf(j->lines, "Content-Type: %s", j->type ? j->type : "text/html");
		if (j->to)
			sprintf(j->lines + k + 1, "Location: %s", j->to);
		else if (j->type && !strcmp(j->type, "application/pdf"))
			sprintf(j->lines + k + 1, "Content-Length: 2300000");
		else if (strstr(sim_web_last, "form.test"))
			sprintf(j->lines + k + 1, "Set-Cookie: who=me; Path=/");
		g->status = j->status;
		g->head = j->lines;
		return WEB_HEAD;
	}
	if (j->at < j->n) {
		g->b = (const uint8_t *)j->text + j->at;
		g->n = (uint32_t)(j->n - j->at < 4000 ? j->n - j->at : 4000);
		j->at += g->n;
		return WEB_BODY;
	}
	return WEB_END;
}
void webnet_drop(int id)
{
	job_t *j = job_of(id);
	if (j)
		job_end(j);
}
void webnet_by_hand(const char *url) { by_hand_near = strstr(url, "//192.168.") != NULL; }
void webnet_shown(const char *url) { (void)url; }
bool webnet_bad(const char *url, char *why, size_t n)
{
	if (strstr(url, "//old.test") && !sim_web_excused) {
		snprintf(why, n, "Its certificate ran out on 1 June 2025. By this P4's clock it is 28 December 2026.");
		return true;
	}
	if (strstr(url, "//192.168.") && sim_web_near) {
		snprintf(why, n, "A page from outside sent you to 192.168.1.1, which is in the network that the P4 is on itself. The sign-in page of a hotel's Wi-Fi is there, and so is the router.");
		return true;
	}
	return false;
}
void webnet_excuse(const char *url)
{
	if (strstr(url, "//old.test"))
		sim_web_excused = true;
	else
		by_hand_near = !(sim_web_near = false);
}
void webnet_safe(const char *url, web_safe_t *s)
{
	memset(s, 0, sizeof(*s));
	if (strncmp(url, "https:", 6))
		return;
	s->how = strstr(url, "//old.test") ? SAFE_EXCUSED : SAFE_YES;
	snprintf(s->owner, sizeof(s->owner), "%s", "Somebody");
	snprintf(s->by, sizeof(s->by), "%s", "Let's Encrypt");
	s->until = 1803859200;
}
int webnet_strict(void *b, int max) { if (max >= 4) memcpy(b, "ST1", 4); return 4; }
void webnet_strict_load(const void *b, int n) { (void)b; (void)n; }
void webnet_strict_forget(void) {}

static web_save_t saving;
static uint32_t save_ms;
char sim_web_saved[400];
// Files that are to be had: put there by a test (NULL: not any more). A test's are written where they are wanted, as they come
static struct { char url[200]; const uint8_t *b; size_t n; } put_[6];
static uint8_t *save_b;
int sim_web_cut;			// it hangs up after so many bytes of the next one
bool sim_web_stands;			// ... or nothing more of it comes
void sim_web_put(const char *url, const void *b, size_t n)
{
	int at = -1;
	for (int i = 0; i < 6; i++)
		if (!strcmp(put_[i].url, url) || (at < 0 && !put_[i].url[0]))
			at = i;
	if (at < 0)
		return;
	snprintf(put_[at].url, sizeof(put_[at].url), "%s", b ? url : "");
	put_[at].b = b;
	put_[at].n = n;
}
bool webnet_save(const char *url, const char *head, const char *path, const char *name)
{
	(void)head;
	if (!on || saving.state == SAVE_GOING)
		return false;
	snprintf(sim_web_saved, sizeof(sim_web_saved), "%s", path);
	memset(&saving, 0, sizeof(saving));
	snprintf(saving.name, sizeof(saving.name), "%s", name);
	saving.state = strstr(url, "gone") ? SAVE_BROKE : SAVE_GOING;
	saving.all = 2300000;
	save_ms = sim_ms;
	free(save_b);
	save_b = NULL;
	for (int i = 0; i < 6; i++)
		if (put_[i].b && !strcmp(put_[i].url, url)) {	// (of its own: what is there may be another one before it has come)
			save_b = malloc(put_[i].n + 1);
			memcpy(save_b, put_[i].b, put_[i].n);
			saving.all = (uint32_t)put_[i].n;
		}
	if (!save_b && strstr(url, "github.com/")) {
		saving.state = SAVE_BROKE;
		snprintf(saving.why, sizeof(saving.why), "The site says no (404).");
	}
	return true;
}
void webnet_saving(web_save_t *s)
{
	if (saving.state == SAVE_GOING) {
		saving.have = sim_web_stands ? 700 : (sim_ms - save_ms) * 1000u;
		if (sim_web_cut && saving.have >= (uint32_t)sim_web_cut) {
			sim_web_cut = 0;
			saving.state = SAVE_BROKE;
			snprintf(saving.why, sizeof(saving.why), "It hung up in the middle.");
		} else if (saving.have >= saving.all) {
			saving.have = saving.all;
			saving.state = SAVE_DONE;
			char part[300];
			snprintf(part, sizeof(part), "%s.part", sim_web_saved);
			FILE *f = save_b ? fopen(part, "wb") : NULL;
			if (f) {
				fwrite(save_b, 1, saving.all, f);
				fclose(f);
				(void)unlink(sim_web_saved);
				if (rename(part, sim_web_saved)) {
					saving.state = SAVE_BROKE;
					snprintf(saving.why, sizeof(saving.why), "It couldn't be given its name.");
				}
			}
		}
	}
	*s = saving;
}
void webnet_save_stop(void) { saving.state = SAVE_NONE; }
static void save_cut(void)
{
	if (saving.state == SAVE_GOING) {
		saving.state = SAVE_BROKE;
		snprintf(saving.why, sizeof(saving.why), "The browser was closed.");
	}
}

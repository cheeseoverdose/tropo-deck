// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "dmfw.h"
#include "dmcps.h"
#include "dmmail.h"
#include "hrcodec.h"
#include "json.h"
#include "sha256.h"
#include "webnet.h"
#include "webtask.h"
#include "wifi.h"
#include "../inbox.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

// Each push of Tropo that builds is a release there: the DM-32UV's image, a .json of the same name that says what it is, and the checks
// of all of them (Tropo's .github/workflows/tropo-build.yml)
#define RELEASE		"https://github.com/cheeseoverdose/tropo/releases/latest/download/"
#define SUMS		"SHA256SUMS"
#define IMAGE_LEAST	0x10000u
#define IMAGE_MOST	0xDC000u		// up to where the radio's codec is
#define BATTERY_LEAST	20			// the radio's, in 100: it mustn't go out in the middle

static bool started;
static fw_job_t J;
static struct {					// kept in the settings
	uint16_t version;
	uint8_t newest, half;			// what was here was the newest there is; HALF_*: an installation was begun, and hasn't been seen to its end
	uint32_t looked;
	char git[9];				// ... that one
} cfg;
#define CFG_VERSION 1
enum { HALF_NOT, HALF_WAITS, HALF_EMPTY };	// the radio waits to be gone on with; its memory was wiped, in its update mode

bool fb_same(const char *a, const char *b)
{
	const size_t n = strlen(a), m = strlen(b), k = n < m ? n : m;
	return k >= 7 && !strncmp(a, b, k);
}

// ---- The builds ------------------------------------------------------------------------------------------------------------------
static fb_t fb[FB_KEEP + 1];
static int nfb;
int fb_count(void) { return nfb; }
bool fb_at(int i, fb_t *b)
{
	if (i < 0 || i >= nfb)
		return false;
	*b = fb[i];
	return true;
}
bool fb_get(const char *git, fb_t *b)
{
	for (int i = 0; i < nfb; i++)
		if (fb_same(fb[i].git, git)) {
			if (b)
				*b = fb[i];
			return true;
		}
	return false;
}

#define MAGIC "TPF1"
typedef struct { char magic[4]; uint32_t n; fb_t b; } head_t;	// a build's own file, beside its image
static bool path_of(const char *name, const char *ext, char *p, size_t n)
{
	const char *r = hw_flash_root();
	return r && snprintf(p, n, "%s/tropo/%s%s", r, name, ext) < (int)n;
}
static bool the_folder(void)
{
	char p[128];
	const char *r = hw_flash_root();
	if (!r || snprintf(p, sizeof(p), "%s/tropo", r) >= (int)sizeof(p))
		return false;
	mkdir(p, 0775);
	return true;
}

// ---- For the files' task: one thing at a time, handed over by its flag ----------------------------------------------------------------
enum { TK_NONE, TK_LIST, TK_SUMS, TK_SAYS, TK_IMAGE, TK_TAKE, TK_LOAD, TK_DELETE, TK_CODEC_FILE, TK_CODEC_KEEP };
static struct {
	volatile bool due, done;
	uint8_t what;
	bool ok;
	char why[160];
	char git[9], name[INBOX_NAME + 8];
	fb_t b, there[FB_KEEP + 1];		// the build that it is about; those that are there
	int n;
	uint8_t *img;
	uint32_t len;				// of what is in img
	bool whole;				// TK_LOAD: with the codec behind it
	fw_codec_t cod;				// the codec that is there
} tk;
static struct {					// what is being fetched
	char image[80], says[84];		// its two files' names,
	uint8_t image_sum[32], says_sum[32];	// ... and their checks
} fe;

static bool begin_task(int what)
{
	if (tk.due || tk.done)
		return false;
	tk.what = (uint8_t)what;
	tk.ok = false;
	tk.why[0] = 0;
	tk.due = true;
	photo_poke();
	return true;
}
static char *text_of(const char *path, size_t most, size_t *n)	// from malloc
{
	FILE *f = fopen(path, "rb");
	char *b = f ? malloc(most + 1) : NULL;
	*n = b ? fread(b, 1, most + 1, f) : 0;
	if (f)
		fclose(f);
	if (!b || !*n || *n > most) {
		free(b);
		return NULL;
	}
	b[*n] = 0;
	return b;
}
static bool the_sum(const char *b, size_t n, const uint8_t want[32])
{
	uint8_t s[32];
	sha256_t h;
	sha256_begin(&h);
	sha256_add(&h, b, n);
	sha256_end(&h, s);
	return !memcmp(s, want, 32);
}
#define NO(...) do { snprintf(tk.why, sizeof(tk.why), __VA_ARGS__); return false; } while (0)
static bool a_name(const char *t, size_t n)	// what a release's file may be called
{
	for (size_t i = 0; i < n; i++)
		if (!((t[i] >= 'a' && t[i] <= 'z') || (t[i] >= 'A' && t[i] <= 'Z') || (t[i] >= '0' && t[i] <= '9') || t[i] == '-' || t[i] == '_' || (t[i] == '.' && i)))
			return false;
	return n > 0;
}
// SHA256SUMS: "<64 figures>  <name>", a line each. One image, and what is said of it
static bool sums_read(char *t)
{
	int images = 0, says = 0;
	fe.image[0] = 0;
	for (int pass = 0; pass < 2; pass++)
		for (const char *l = t; *l;) {
			const size_t k = strcspn(l, "\r\n");
			uint8_t s[32];
			if (k > 66 && k < 64 + 2 + sizeof(fe.image) && sha256_hex(l, s) && l[64] == ' ' && a_name(l + 66, k - 66)) {
				const char *const name = l + 66;
				const size_t m = k - 66;
				if (!pass && m > 4 && !memcmp(name + m - 4, ".bin", 4)) {
					images++;
					snprintf(fe.image, sizeof(fe.image), "%.*s", (int)m, name);
					snprintf(fe.says, sizeof(fe.says), "%.*s.json", (int)m - 4, name);
					memcpy(fe.image_sum, s, 32);
				} else if (pass && m == strlen(fe.says) && !memcmp(name, fe.says, m)) {
					says++;
					memcpy(fe.says_sum, s, 32);
				}
			}
			l += k;
			l += strspn(l, "\r\n");
		}
	return images == 1 && says == 1;
}
// What a build's .json says of it (RadioFoundry's rfoundry-release/1): for this radio, that file, those bytes, no codec
static bool says_read(const char *t, size_t n, const char *image, fb_t *b)
{
	char s[80];
	int64_t v;
	const js_t o = js_open(t, n), img = js_get(o, "image"), tropo = js_get(o, "tropo");
	memset(b, 0, sizeof(*b));
	if (!js_text(js_get(o, "format"), s, sizeof(s)) || strcmp(s, "rfoundry-release/1"))
		NO("What goes with it (its .json) isn't what a build of Tropo has.");
	if (!js_text(js_get(o, "board"), s, sizeof(s)) || strcmp(s, "dm32"))
		NO("That one is for another radio, not for the DM-32UV.");
	if (!js_text(js_get(img, "file"), s, sizeof(s)) || strcmp(s, image))
		NO("The .json is another build's.");
	if (!js_whole(js_get(img, "size"), IMAGE_LEAST, IMAGE_MOST, &v))
		NO("It hasn't the size of a Tropo for the DM-32UV.");
	b->bytes = (uint32_t)v;
	if (!js_text(js_get(img, "sha256"), s, sizeof(s)) || strlen(s) != 64 || !sha256_hex(s, b->sum))
		NO("The .json has no check for it.");
	if (js_true(js_get(js_get(o, "codec"), "included")))
		NO("It has a codec in it, which a release never has.");
	if (!js_text(js_get(o, "git"), s, sizeof(s)) || strlen(s) != 8 || strspn(s, "0123456789abcdef") != 8)
		NO("The .json doesn't say which build it is.");
	memcpy(b->git, s, 9);
	char u[200];
	if (js_text(js_get(tropo, "subject"), u, sizeof(u)))
		d_from_utf8(b->subject, sizeof(b->subject), (const uint8_t *)u, (int)strlen(u));
	if (js_whole(js_get(tropo, "committed"), 946684800, 4102444800, &v))
		b->utc = (uint32_t)(v - 946684800);
	return true;
}
// Is that file the image that was spoken of? It is read through, and copied as it is read when "to" is given
static bool image_right(const char *path, const char *to, const fb_t *b, uint8_t *into)
{
	enum { PIECE = 8192 };
	static const char board[] = "DM-32UV";	// (each build has its radio's name in it, with a nought after it)
	uint8_t *const p = malloc(PIECE + sizeof(board)), s[32];
	FILE *f = p ? fopen(path, "rb") : NULL, *g = f && to ? fopen(to, "wb") : NULL;
	sha256_t h;
	uint32_t at = 0;
	size_t n, kept = 0;
	bool named = false, wrote = !to || g;
	sha256_begin(&h);
	while (f && wrote && (n = fread(p + kept, 1, PIECE, f)) > 0) {
		sha256_add(&h, p + kept, n);
		wrote = !g || fwrite(p + kept, 1, n, g) == n;
		if (into && at + n <= b->bytes)
			memcpy(into + at, p + kept, n);
		at += (uint32_t)n;
		for (size_t i = 0; !named && i + sizeof(board) <= kept + n; i++)
			named = !memcmp(p + i, board, sizeof(board));
		const size_t all = kept + n;		// (it may lie across two of these)
		kept = all < sizeof(board) - 1 ? all : sizeof(board) - 1;
		memmove(p, p + all - kept, kept);
	}
	if (f)
		fclose(f);
	if (g)
		wrote = fclose(g) == 0 && wrote;
	sha256_end(&h, s);
	free(p);
	const bool right = f && wrote && at == b->bytes && !memcmp(s, b->sum, 32) && named;
	if (!right && g)
		remove(to);
	if (!f)
		NO("It can't be read.");
	if (!wrote)
		NO("The P4's memory has no room for it.");
	if (at != b->bytes || memcmp(s, b->sum, 32))
		NO("It didn't come through whole: its check isn't right.");
	if (!named)
		NO("That one isn't for a DM-32UV.");
	return true;
}
static bool keep(const char *image, bool copy, bool file)	// it is one of ours from now on, with what is said of it in tk.b
{
	char p[128], tmp[132], to[128];
	head_t h = { .n = sizeof(h), .b = tk.b };
	h.b.file = file;
	memcpy(h.magic, MAGIC, 4);
	if (!the_folder() || !path_of(tk.b.git, ".bin", to, sizeof(to)) || !path_of(tk.b.git, ".tpf", p, sizeof(p)))
		NO("The P4 has nowhere to keep it.");
	snprintf(tmp, sizeof(tmp), "%.*s.new", (int)strlen(p) - 4, p);
	remove(p);					// (while its image is changed it isn't there)
	if (!image_right(image, copy ? to : NULL, &tk.b, NULL))
		return false;
	if (!copy) {
		remove(to);
		if (rename(image, to))
			NO("It couldn't be kept.");
	}
	FILE *f = fopen(tmp, "wb");
	bool ok = f && fwrite(&h, 1, sizeof(h), f) == sizeof(h);
	if (f)
		ok = fclose(f) == 0 && ok;
	if (!ok || rename(tmp, p)) {
		remove(tmp);
		remove(to);
		NO("The P4's memory has no room for it.");
	}
	return true;
}
// The codec's file: a head, and it as it goes behind Tropo
#define CODEC_MAGIC "TPC1"
typedef struct { char magic[4]; uint32_t n; uint8_t radio, pad[3]; char name[40]; } codec_head_t;
static bool codec_get(uint8_t *into, fw_codec_t *c)	// true: it is there, and right
{
	char p[128];
	codec_head_t h;
	uint32_t n = 0;
	memset(c, 0, sizeof(*c));
	FILE *f = path_of("codec", "", p, sizeof(p)) ? fopen(p, "rb") : NULL;
	const bool ok = f && fread(&h, 1, sizeof(h), f) == sizeof(h) && !memcmp(h.magic, CODEC_MAGIC, 4) && h.n <= HRC_MOST && !h.name[sizeof(h.name) - 1] &&
			fread(into, 1, h.n, f) == h.n && hrc_right(into, h.n, &n, &c->tag) && n == h.n;
	if (f)
		fclose(f);
	if (!ok)
		return false;
	c->n = n;
	c->check = dl_u32(into + 64);
	c->radio = h.radio;
	memcpy(c->name, h.name, sizeof(c->name));
	return true;
}
static bool codec_put(const uint8_t *b, uint32_t n, bool radio, const char *name)
{
	char p[128], tmp[132];
	codec_head_t h = { .n = n, .radio = radio };
	memcpy(h.magic, CODEC_MAGIC, 4);
	snprintf(h.name, sizeof(h.name), "%s", name);
	if (!the_folder() || !path_of("codec", "", p, sizeof(p)))
		NO("The P4 has nowhere to keep it.");
	snprintf(tmp, sizeof(tmp), "%s.new", p);
	FILE *f = fopen(tmp, "wb");
	bool ok = f && fwrite(&h, 1, sizeof(h), f) == sizeof(h) && fwrite(b, 1, n, f) == n;
	if (f)
		ok = fclose(f) == 0 && ok;
	if (ok)
		remove(p);
	if (!ok || rename(tmp, p)) {
		remove(tmp);
		NO("The P4's memory has no room for it.");
	}
	return true;
}
static bool tk_codec_file(void)			// tk.name: its maker's firmware file, in inbox/
{
	char p[128];
	struct stat st;
	const char *r = hw_sd_ok() ? hw_sd_root() : hw_flash_root();
	if (!r || !inbox_path(r, tk.name, p, sizeof(p)) || stat(p, &st))
		NO("It can't be read.");
	if (st.st_size < 0x10000 || st.st_size > (long)HRC_FILE_MOST)
		NO("That isn't a firmware file of the DM-32UV's maker: it hasn't the size of one.");
	uint8_t *const b = malloc(HRC_FILE_MOST), *const out = malloc(HRC_MOST);
	FILE *f = b && out ? fopen(p, "rb") : NULL;
	const uint32_t n = f ? (uint32_t)fread(b, 1, HRC_FILE_MOST, f) : 0;
	if (f)
		fclose(f);
	const hrc_file_t *const h = n && n == (uint32_t)st.st_size ? hrc_known(b, n) : NULL;
	const uint32_t k = h ? hrc_make(h, b, out) : 0;
	const bool ours = n > 9 && !memcmp(b, "BFUV32-V2", 9);
	const bool ok = k && codec_put(out, k, false, h->name);
	free(b);
	free(out);
	if (!b || !out)
		NO("The P4 has no memory for it at the moment: close the web browser or the 3D map.");
	if (!n)
		NO("It can't be read.");
	if (!k)
		NO("%s", ours ? "It is a firmware of the DM-32UV's maker, but not one that Tropo knows the codec of. DM32.01.01.049.bin is one that it does." :
		   "That isn't a firmware file of the DM-32UV's maker.");
	return ok;
}
static bool list_them(void)			// those that are there, the newest first; what is left of others goes
{
	uint8_t *const c = malloc(HRC_MOST);
	if (c)
		(void)codec_get(c, &tk.cod);
	free(c);
	char p[300], q[300];
	const char *r = hw_flash_root();
	tk.n = 0;
	if (!r)
		return true;
	snprintf(p, sizeof(p), "%s/tropo", r);
	DIR *d = opendir(p);
	for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
		const size_t k = strlen(e->d_name);
		head_t h;
		struct stat st;
		if (k != 12 || strcmp(e->d_name + 8, ".tpf") || snprintf(p, sizeof(p), "%s/tropo/%s", r, e->d_name) >= (int)sizeof(p))
			continue;
		FILE *f = fopen(p, "rb");
		const bool ok = f && fread(&h, 1, sizeof(h), f) == sizeof(h) && !memcmp(h.magic, MAGIC, 4) && h.n == sizeof(h) && !h.b.git[8] && !h.b.subject[sizeof(h.b.subject) - 1] && !strncmp(h.b.git, e->d_name, 8);
		if (f)
			fclose(f);
		snprintf(q, sizeof(q), "%s/tropo/%.8s.bin", r, e->d_name);
		if (!ok || stat(q, &st) || (uint32_t)st.st_size != h.b.bytes)
			continue;
		int i = tk.n < FB_KEEP + 1 ? tk.n++ : FB_KEEP;
		while (i > 0 && tk.there[i - 1].utc < h.b.utc) {
			tk.there[i] = tk.there[i - 1];
			i--;
		}
		tk.there[i] = h.b;
	}
	if (d)
		closedir(d);
	return true;
}
static bool tk_sums(void)
{
	char p[128];
	size_t n = 0;
	char *t = path_of("sums", "", p, sizeof(p)) ? text_of(p, 16384, &n) : NULL;
	const bool ok = t && sums_read(t);
	free(t);
	remove(p);
	if (!ok)
		NO("What the release has in it can't be made out.");
	return true;
}
static bool tk_says(void)
{
	char p[128];
	size_t n = 0;
	char *t = path_of("says", "", p, sizeof(p)) ? text_of(p, 65536, &n) : NULL;
	remove(p);
	if (!t)
		NO("What the release says of its image can't be read.");
	bool ok = the_sum(t, n, fe.says_sum);
	if (!ok)
		snprintf(tk.why, sizeof(tk.why), "What the release says of its image didn't come through whole.");
	ok = ok && says_read(t, n, fe.image, &tk.b);
	free(t);
	if (ok && memcmp(tk.b.sum, fe.image_sum, 32))
		NO("The release has two checks for its image, and they differ.");
	return ok;
}
static bool tk_take(void)				// tk.name: the .bin's
{
	char bin[128], js[132], want[INBOX_NAME + 12];
	const char *r = hw_sd_ok() ? hw_sd_root() : hw_flash_root();
	const size_t k = strlen(tk.name);
	size_t n = 0;
	if (!r || k < 5 || !inbox_path(r, tk.name, bin, sizeof(bin)))
		NO("It can't be read.");
	snprintf(want, sizeof(want), "%.*s.json", (int)k - 4, tk.name);
	snprintf(js, sizeof(js), "%.*s.json", (int)strlen(bin) - 4, bin);
	char *t = text_of(js, 65536, &n);
	if (!t)
		NO("A build is two files. Put the .json that goes with it into inbox/ as well: it says which build it is and has its check.");
	const bool ok = says_read(t, n, tk.name, &tk.b);
	free(t);
	return ok && keep(bin, true, true);
}
static bool tk_load(void)				// tk.git's, into tk.img
{
	char p[128];
	fb_t b;
	for (int i = 0; i < nfb; i++)
		if (!strcmp(fb[i].git, tk.git)) {
			b = fb[i];
			tk.img = path_of(b.git, ".bin", p, sizeof(p)) ? malloc(tk.whole ? DM_FW_MOST : b.bytes) : NULL;
			if (!tk.img)
				NO("The P4 has no memory for it at the moment: close the web browser or the 3D map.");
			tk.b = b;
			bool ok = image_right(p, NULL, &b, tk.img);
			tk.len = b.bytes;
			if (ok && tk.whole) {
				fw_codec_t c;
				memset(tk.img + b.bytes, 0xFF, DM_FW_CODEC - b.bytes);
				ok = codec_get(tk.img + DM_FW_CODEC, &c);
				tk.len = DM_FW_CODEC + c.n;
				if (!ok)
					snprintf(tk.why, sizeof(tk.why), "The codec that was here can't be read any more.");
			}
			if (ok)
				return true;
			free(tk.img);
			tk.img = NULL;
			return false;
		}
	NO("That build isn't here any more.");
}
static bool work(void)
{
	char p[128];
	if (!tk.due || tk.done)
		return false;
	if (tk.what != TK_CODEC_KEEP)		// (that one brings it)
		tk.img = NULL;
	switch (tk.what) {
	case TK_SUMS: tk.ok = tk_sums(); break;
	case TK_SAYS: tk.ok = tk_says(); break;
	case TK_IMAGE: tk.ok = path_of("image", "", p, sizeof(p)) && keep(p, false, false); break;
	case TK_TAKE: tk.ok = tk_take(); break;
	case TK_LOAD: tk.ok = tk_load(); break;
	case TK_CODEC_FILE: tk.ok = tk_codec_file(); break;
	case TK_CODEC_KEEP: tk.ok = codec_put(tk.img, tk.len, true, ""); break;
	case TK_DELETE:
		if (path_of(tk.git, ".tpf", p, sizeof(p)))
			remove(p);
		if (path_of(tk.git, ".bin", p, sizeof(p)))
			remove(p);
		tk.ok = true;
		break;
	default: tk.ok = true; break;
	}
	if (tk.what != TK_LOAD && tk.what != TK_SUMS && tk.what != TK_SAYS)
		(void)list_them();
	tk.done = true;
	ui_dirty_from_task();
	return true;
}

// ---- The job -----------------------------------------------------------------------------------------------------------------------------
enum { S_NONE, S_NET, S_SUMS, S_SUMS_READ, S_SAYS, S_SAYS_READ, S_IMAGE, S_IMAGE_READ, S_TAKE, S_CODEC, S_BACKUP, S_LOAD, S_RADIO, S_SURE, S_SAYS_SO };	// SURE: what went in in its update mode is looked at once more; then what the radio says it runs
static struct { uint8_t step, task; bool asked, stop, lent; int again; uint32_t since, have, moved_ms; char git[9]; uint8_t *img; uint32_t n, bytes; int keys; } go;	// task: what it waits for of the files' task
static bool listed;
static fw_codec_t cod;
static char gone[FB_KEEP + 1][9];		// builds that are to go, when nothing else is being done
static int ngone;

const fw_job_t *fw_job(void) { return &J; }
void fw_said(void)
{
	if (!J.going && J.what) {
		memset(&J, 0, sizeof(J));
		ui_dirty();
	}
}
static void step(int s, const char *what)
{
	go.step = (uint8_t)s;
	go.task = 255;
	go.asked = false;
	go.since = hw_ms();
	J.step = what;
	J.done = J.of = 0;
	J.unit = "";
	J.can_stop = s < S_RADIO;
	J.quiet = false;
	ui_dirty();
}
static void over(bool ok, const char *say)
{
	if (go.lent)
		webtask_lend(&J, false);
	free(go.img);
	memset(&go, 0, sizeof(go));
	go.keys = -1;
	J.going = J.can_stop = J.quiet = false;
	J.ok = ok;
	snprintf(J.say, sizeof(J.say), "%s", say);
	ui_dirty();
}
static const char *begin(int what)
{
	if (J.going)
		return "Something is being done already";
	if (!listed)
		return "A moment: the P4 is looking at what it has";
	memset(&J, 0, sizeof(J));
	memset(&go, 0, sizeof(go));
	go.keys = -1;
	J.what = (uint8_t)what;
	J.going = true;
	J.unit = "";
	return NULL;
}
const char *fw_fetch(void)
{
	if (!net_up())
		return "The P4 isn't on the internet: pick a network in Settings > Wi-Fi";
	if (dm_topo_fetches())
		return "The contour map is being fetched: once that is done";
	const char *why = begin(FJ_FETCH);
	if (!why)
		step(S_NET, "Looking on GitHub");
	return why;
}
const char *fw_take(const char *name)
{
	const char *why = begin(FJ_TAKE);
	if (why)
		return why;
	snprintf(tk.name, sizeof(tk.name), "%s", name);
	step(S_TAKE, "Looking it over");
	return NULL;
}
bool fw_codec(fw_codec_t *c)
{
	*c = cod;
	return cod.n != 0;
}
const char *fw_codec_take(const char *name)
{
	const char *why = begin(FJ_CODEC);
	if (why)
		return why;
	snprintf(tk.name, sizeof(tk.name), "%s", name);
	step(S_CODEC, "Looking it over");
	return NULL;
}
int fw_keys(void) { return J.going && J.what == FJ_UPDATE && go.step == S_RADIO ? go.keys : -1; }
bool fw_empty(void) { return cfg.half == HALF_EMPTY && !J.going; }
bool fw_waits(void)
{
	dm_fw_t f;
	dm32_fw(&f);
	return f.waits && !J.going;
}
bool fw_half(char git[9])
{
	memcpy(git, cfg.git, 9);
	return cfg.half && cfg.git[0];
}
const char *fw_can(void)
{
	static char why[100];
	const dm_view_t *v = dm_now();
	const char *w = dm32_fw_can();
	if (w || fw_waits())
		return w;
	if (v->radio.bat_pct >= 0 && v->radio.bat_pct < BATTERY_LEAST) {
		snprintf(why, sizeof(why), "Charge the radio first: its battery is at %d %%, and it mustn't go out in the middle", v->radio.bat_pct);
		return why;
	}
	if (cps_job()->going && cps_job()->what != CJ_LOOK)
		return "The codeplug is being read or written: once that is done";
	if (dm_topo_busy())
		return "The radio's contour map is being loaded: once that is done";
	if (dm_mail_holds(ML_FM) || dm_mail_holds(ML_DMR) || dm_mail_holds(ML_70CM))
		return "A mail check-in is going on: once that is done";
	return NULL;
}
static void keep_cfg(void) { hw_kv_set("dmfw", &cfg, sizeof(cfg)); }
const char *fw_update_can(void)
{
	const dm_view_t *v = dm_now();
	return !dm32_wanted() ? "The USB port is off" : v->state < DM_LOOKING ? "There is no cable in the P4's USB socket" :
	       cps_job()->going && cps_job()->what != CJ_LOOK ? "The codeplug is being read or written: once that is done" : dm_topo_busy() ? "The radio's contour map is being loaded: once that is done" :
	       !cod.n ? "It needs the radio's codec: take it from its maker's firmware file first" : NULL;
}
const char *fw_update(const char *git)
{
	fb_t b;
	const char *why = fw_update_can();
	if (!why && !fb_get(git, &b))
		why = "That build isn't here any more";
	if (!why)
		why = begin(FJ_UPDATE);
	if (why)
		return why;
	memcpy(go.git, b.git, 9);
	memcpy(J.git, b.git, 9);
	step(S_LOAD, "Getting ready");
	return NULL;
}
const char *fw_install(const char *git)
{
	fb_t b;
	const char *why = fw_can();
	if (why)
		return why;
	if (!fb_get(git, &b))
		return "That build isn't here any more";
	const bool waits = fw_waits();
	why = begin(FJ_INSTALL);
	if (why)
		return why;
	memcpy(go.git, b.git, 9);
	memcpy(J.git, b.git, 9);
	if (waits || cps_can())				// (a radio that waits has no codeplug to give, and an old Tropo can't)
		step(S_LOAD, "Getting ready");
	else
		step(S_BACKUP, "Keeping its codeplug");
	return NULL;
}
const char *fw_restart(void)
{
	const char *why = begin(FJ_RESTART);
	if (why)
		return why;
	why = dm32_fw_restart();
	if (why) {
		memset(&J, 0, sizeof(J));
		return why;
	}
	step(S_RADIO, "Starting the radio");
	return NULL;
}
void fw_stop(void)
{
	if (!J.going || !J.can_stop)
		return;
	go.stop = true;
	if (go.step == S_BACKUP)
		cps_stop();
	else if (go.step == S_RADIO)
		dm32_fw_stop();
}
uint32_t fw_looked(bool *newest)
{
	*newest = cfg.newest;
	return cfg.looked;
}
bool fw_holds(void) { return J.going && (go.step == S_BACKUP || go.step == S_LOAD || go.step >= S_RADIO); }

void fb_delete(const char *git)
{
	for (int i = 0; i < nfb; i++)
		if (!strcmp(fb[i].git, git)) {
			if (ngone < FB_KEEP + 1)
				memcpy(gone[ngone++], fb[i].git, 9);
			memmove(fb + i, fb + i + 1, sizeof(fb[0]) * (size_t)(nfb - i - 1));
			nfb--;
			ui_dirty();
			return;
		}
}
static void took_list(void)			// those that are there; of more than are kept the oldest goes, but not the radio's own
{
	const dm_view_t *v = dm_now();
	nfb = tk.n;
	memcpy(fb, tk.there, sizeof(fb));
	cod = tk.cod;
	dm32_fw_codec_known(cod.n ? cod.check : 0);
	for (int i = 0; i < ngone; i++)
		for (int k = 0; k < nfb; k++)
			if (!strcmp(fb[k].git, gone[i])) {
				memmove(fb + k, fb + k + 1, sizeof(fb[0]) * (size_t)(nfb - k - 1));
				nfb--;
			}
	if (nfb > FB_KEEP) {
		int i = nfb - 1;
		while (i > 0 && ((v->state == DM_READY && fb_same(fb[i].git, v->firmware)) || fb_same(fb[i].git, tk.b.git)))
			i--;
		fb_delete(fb[i].git);
	}
	listed = true;
	ui_dirty();
}

// One of the release's files comes. True: it is there. False: not yet, or it is over
static bool comes(const char *name, const char *as, uint32_t most, const char *unit)
{
	char url[200], p[128];
	web_save_t s;
	net_use();
	if (!go.asked) {
		snprintf(url, sizeof(url), "%s%s", RELEASE, name);
		if (!the_folder() || !path_of(as, "", p, sizeof(p))) {
			over(false, "The P4 has nowhere to put it.");
			return false;
		}
		if (webtask_lend(&J, true)) {
			go.lent = true;
			webnet_save_stop();
			go.asked = webnet_save(url, NULL, p, name);
			go.have = 0;
			go.moved_ms = hw_ms();
		}
		if (!go.asked && hw_ms() - go.since > 15000u)	// (the browser may be opening or closing just now, or fetching a file)
			over(false, "The P4's web part is busy. Try again in a moment.");
		return false;
	}
	webnet_saving(&s);
	if (s.state == SAVE_DONE) {
		webnet_save_stop();
		return true;
	}
	if (go.stop || (s.state == SAVE_GOING && (s.have > most || s.all > most))) {
		webnet_save_stop();
		over(false, go.stop ? "Stopped." : "What the release has there is too big to be Tropo for the radio.");
		return false;
	}
	if (s.state == SAVE_GOING && (s.have != go.have || hw_ms() - go.moved_ms < 60000u)) {
		if (s.have != go.have) {
			go.have = s.have;
			go.moved_ms = hw_ms();
		}
		if (unit[0] && ((int)s.have / 1024 != J.done || (int)s.all / 1024 != J.of)) {
			J.done = (int)s.have / 1024;
			J.of = (int)s.all / 1024;
			J.unit = unit;
			ui_dirty();
		}
		return false;
	}
	char b[200];
	snprintf(b, sizeof(b), "%.150s", s.state == SAVE_BROKE && s.why[0] ? s.why : "It didn't come.");
	webnet_save_stop();
	if (go.again++ < 2) {			// a new release may have come in between, or the browser was closed: from the beginning
		step(S_NET, J.step);
		return false;
	}
	over(false, b);
	return false;
}
static bool read_by(int what)			// the files' task has done it, and it is right
{
	if (!go.asked) {
		go.asked = begin_task(what);
		go.task = (uint8_t)what;
		return false;
	}
	if (!tk.done || tk.what != what)
		return false;
	const bool ok = tk.ok;
	char why[sizeof(tk.why)];
	memcpy(why, tk.why, sizeof(why));
	if (what == TK_IMAGE || what == TK_TAKE || what == TK_CODEC_FILE)
		took_list();
	if (what == TK_LOAD) {
		go.img = tk.img;
		go.n = tk.len;
		go.bytes = tk.b.bytes;
		tk.img = NULL;
	}
	tk.due = tk.done = false;
	if (!ok || go.stop)
		over(false, ok ? "Stopped." : why);
	return ok && J.going;
}
static void looked(bool newest)
{
	cfg.looked = app_time();
	cfg.newest = newest;
	keep_cfg();
}
static void half(int how)			// written down before anything is sent: whatever happens then, it is known the next time
{
	if (cfg.half == how && !memcmp(cfg.git, go.git, 9))
		return;
	cfg.half = (uint8_t)how;
	memcpy(cfg.git, go.git, 9);
	keep_cfg();
	dm32_fw_look(how == HALF_WAITS);
}
static char also[130], but[200];		// ... and what is to be said with that
static void sure(const char *a, const char *b)	// it runs what it was given in its update mode. b: that couldn't be looked at once more, and why
{
	snprintf(also, sizeof(also), "%s", a);
	snprintf(but, sizeof(but), "%s", b ? b : "");
	step(S_SAYS_SO, "Starting the radio");
}
static void says_so(void)
{
	char b[260];
	const char *const c = dm_now()->codec;
	snprintf(b, sizeof(b), "The radio runs %s now%s%s.%s%s%s", go.git, c[0] ? ", with its codec " : "", c, also, but[0] ? " It couldn't be looked at once more: " : "", but);
	if (!c[0])
		snprintf(b, sizeof(b), "The radio runs %s now, but says that it has no codec: DMR voice is off. Do it once more.", go.git);
	J.warn = !c[0] || but[0];
	over(true, b);
}
static void keys_go(void)			// ... in its update mode
{
	dm_fw_t f;
	if (!go.asked) {
		const char *why = dm32_fw_update(go.img, go.n, go.git);
		if (why) {
			over(false, why);
			return;
		}
		go.asked = true;
	}
	dm32_fw(&f);
	if (dm32_fw_going()) {
		const char *const w = f.stage == DMFW_KEYS ? "Waiting for the radio" : f.stage == DMFW_WIPE ? "Making room in it" : f.stage == DMFW_WRITE ? "Writing" : "Starting the radio";
		const int keys = f.stage == DMFW_KEYS ? f.done : -1, done = f.stage == DMFW_KEYS ? 0 : f.done;
		if (f.stage == DMFW_WIPE)
			half(HALF_EMPTY);
		if (J.step != w || J.done != done || J.of != f.of || J.quiet != f.quiet || go.keys != keys) {
			J.step = w;
			J.done = done;
			J.of = f.of;
			J.unit = "KB";
			J.quiet = f.quiet;
			go.keys = keys;
			J.can_stop = keys >= 0 && !go.stop;
			ui_dirty();
		}
		return;
	}
	go.keys = -1;
	if (f.stage == DMFW_DONE && f.left == DMFL_SAME) {
		half(HALF_NOT);
		step(S_SURE, "Starting the radio");
		return;
	}
	if (f.left == DMFL_OTHER)
		half(HALF_NOT);
	J.warn = f.stage == DMFW_DONE;
	over(f.stage == DMFW_DONE, f.why);
}
static void radio_goes(void)
{
	static const char *const what[] = { "", "Making room in it", "Reading its memory", "Writing", "Checking all of it", "Starting the radio" };
	dm_fw_t f;
	char b[260];
	const char *why;
	if (!go.asked) {
		half(HALF_WAITS);
		why = dm32_fw_install(go.img, go.bytes, go.git);
		if (why) {
			half(HALF_NOT);
			if (J.what == FJ_UPDATE)
				sure("", why);
			else
				over(false, why);
			return;
		}
		go.asked = true;
	}
	dm32_fw(&f);
	if (dm32_fw_going()) {
		const char *const w = f.stage == DMFW_CODEC ? "Keeping a copy of its codec" : f.stage >= DMFW_ENTER && f.stage <= DMFW_RESTART ? what[f.stage] : "";
		const int done = f.stage == DMFW_ENTER ? f.done / 1024 : f.done, of = f.stage == DMFW_ENTER ? f.of / 1024 : f.of;
		if (J.step != w || J.done != done || J.of != of || J.quiet != f.quiet) {
			J.step = w;
			J.done = done;
			J.of = of;
			J.unit = f.stage == DMFW_ENTER || f.stage == DMFW_CODEC ? "KB" : "pieces of 4 KB";
			J.quiet = f.quiet;
			J.can_stop = J.what == FJ_INSTALL && (f.stage < DMFW_WRITE || f.stage == DMFW_CODEC) && !go.stop;
			ui_dirty();
		}
		return;
	}
	if (J.what == FJ_RESTART) {
		if (f.left == DMFL_SAME)
			half(HALF_NOT);
		J.warn = f.left != DMFL_SAME;
		over(f.stage == DMFW_NONE, f.stage == DMFW_NONE && f.left == DMFL_SAME ? "The radio is on again, with what was in it." : f.why);
		return;
	}
	if (f.left == DMFL_SAME || f.left == DMFL_OTHER)	// (else it may still wait: that is asked for until it is seen to run)
		half(HALF_NOT);
	if (J.what == FJ_UPDATE) {
		if (f.stage == DMFW_DONE && f.left == DMFL_SAME && f.same < f.pieces)
			snprintf(b, sizeof(b), " %u of its %u pieces weren't right and were written once more, and now all of it is.", (unsigned)(f.pieces - f.same), (unsigned)f.pieces);
		if (f.stage == DMFW_DONE || f.left == DMFL_SAME)
			sure(f.stage != DMFW_DONE ? "" : f.same < f.pieces ? b : " All of it was looked at once more, and is right.", f.stage != DMFW_DONE || f.left != DMFL_SAME ? f.why : NULL);
		else
			over(false, f.why);
		return;
	}
	if (f.stage == DMFW_DONE && f.left == DMFL_SAME)
		snprintf(b, sizeof(b), f.same == f.pieces ? "The radio runs %s. It was all there already: nothing had to be written, and all of it was checked." :
			 "The radio runs %s now. %u of its %u pieces weren't there yet and were written, and all of it was checked.", go.git, (unsigned)(f.pieces - f.same), (unsigned)f.pieces);
	else
		snprintf(b, sizeof(b), "%s", f.why);
	J.warn = f.stage == DMFW_DONE && f.left != DMFL_SAME;
	over(f.stage == DMFW_DONE, b);
}
static void run(void)
{
	fb_t b;
	switch (go.step) {
	case S_NET:
		step(S_SUMS, J.step);
		break;
	case S_SUMS:
		if (comes(SUMS, "sums", 16384, ""))
			step(S_SUMS_READ, J.step);
		break;
	case S_SUMS_READ:
		if (read_by(TK_SUMS))
			step(S_SAYS, J.step);
		break;
	case S_SAYS:
		if (comes(fe.says, "says", 65536, ""))
			step(S_SAYS_READ, J.step);
		break;
	case S_SAYS_READ:
		if (!read_by(TK_SAYS))
			break;
		if (fb_get(tk.b.git, &b)) {
			char t[120];
			looked(true);
			snprintf(t, sizeof(t), "There is nothing newer: %s is the newest, and it is here.", b.git);
			over(true, t);
			break;
		}
		looked(false);
		step(S_IMAGE, "Fetching the newest");
		break;
	case S_IMAGE:
		if (comes(fe.image, "image", IMAGE_MOST, "KB"))
			step(S_IMAGE_READ, "Looking it over");
		break;
	case S_IMAGE_READ:
	case S_TAKE:
		if (read_by(go.step == S_TAKE ? TK_TAKE : TK_IMAGE)) {
			char t[160];
			if (go.step == S_IMAGE_READ)
				looked(true);
			snprintf(t, sizeof(t), "%s is here now, whole and for this radio.", tk.b.git);
			over(true, t);
		}
		break;
	case S_CODEC:
		if (read_by(TK_CODEC_FILE)) {
			char t[160];
			snprintf(t, sizeof(t), "The codec out of %s is here now, whole.", cod.name);
			over(true, t);
		}
		break;
	case S_BACKUP:
		if (!go.asked) {
			const char *why = cps_before_firmware();
			if (why)
				over(false, why);
			go.asked = true;
			break;
		}
		if (cps_job()->going) {
			if (J.done != cps_job()->done || J.of != cps_job()->of) {
				J.done = cps_job()->done;
				J.of = cps_job()->of;
				J.unit = "blocks";
				ui_dirty();
			}
			break;
		}
		if (!cps_job()->ok || go.stop) {
			char t[260];
			snprintf(t, sizeof(t), "%s", go.stop ? "Stopped. Nothing in the radio has changed." : cps_job()->say);
			cps_said();
			over(false, t);
			break;
		}
		cps_said();
		step(S_LOAD, "Getting ready");
		break;
	case S_LOAD:
		if (!go.asked) {
			memcpy(tk.git, go.git, 9);
			tk.whole = J.what == FJ_UPDATE;
		}
		if (read_by(TK_LOAD))
			step(S_RADIO, J.what == FJ_UPDATE ? "Waiting for the radio" : "Making room in it");
		break;
	case S_RADIO:
		if (J.what == FJ_RESTART)
			go.asked = true;
		if (J.what == FJ_UPDATE)
			keys_go();
		else
			radio_goes();
		break;
	case S_SAYS_SO:				// (what the radio says of itself comes a moment after it is there)
		if (dm_now()->state == DM_READY)
			says_so();
		else if (hw_ms() - go.since > 60000u)
			J.warn = true, over(true, but[0] ? but : "It is all in the radio, but it doesn't answer. If its screen comes on as always, all is well.");
		break;
	case S_SURE:
		if (go.asked || dm_now()->state == DM_READY)
			radio_goes();
		else if (hw_ms() - go.since > 10000u)
			sure("", "The radio went away again.");
		break;
	default: break;
	}
}

// ---- Behind the page -----------------------------------------------------------------------------------------------------------------------
void dm_fw_start(void)
{
	if (!hw_kv_get("dmfw", &cfg, sizeof(cfg)) || cfg.version != CFG_VERSION || cfg.git[8]) {
		memset(&cfg, 0, sizeof(cfg));
		cfg.version = CFG_VERSION;
	}
	if (cfg.half == HALF_WAITS)
		dm32_fw_look(true);
	go.keys = -1;
	photo_also(work);
	started = true;
}
void dm_fw_poll(void)
{
	if (!started)
		return;
	if (tk.done && !(go.step && go.asked && tk.what == go.task)) {	// one that nobody waits for: before the job, which may want the next
		if (tk.what == TK_LIST || tk.what == TK_DELETE || tk.what == TK_TAKE || tk.what == TK_IMAGE || tk.what == TK_CODEC_FILE || tk.what == TK_CODEC_KEEP)
			took_list();
		free(tk.img);
		tk.img = NULL;
		tk.due = tk.done = false;
	}
	if (go.step)
		run();
	if (!listed && !tk.due)
		(void)begin_task(TK_LIST);
	if (listed && ngone && !go.step && !tk.due && !tk.done) {
		memcpy(tk.git, gone[--ngone], 9);
		(void)begin_task(TK_DELETE);
	}
	uint32_t n;
	const uint8_t *const c = listed && !tk.due && !tk.done && !(go.step && go.step < S_BACKUP) ? dm32_fw_codec(&n) : NULL;
	if (c) {					// the radio's codec has been read, on the way to putting Tropo on it: it is kept
		tk.img = malloc(n);
		tk.len = n;
		if (tk.img) {
			memcpy(tk.img, c, n);
			(void)begin_task(TK_CODEC_KEEP);
		}
		dm32_fw_codec_taken();
	}
	if (tk.due && !tk.done)
		photo_poke();
	// an installation that was cut short has come to its end somehow: the radio is on, and runs something
	const dm_view_t *v = dm_now();
	if (cfg.half && !J.going && v->state == DM_READY && !dm32_fw_going()) {
		cfg.half = 0;
		keep_cfg();
		dm32_fw_look(false);
		ui_dirty();
	}
}

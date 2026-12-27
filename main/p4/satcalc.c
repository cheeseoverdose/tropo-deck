// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "satcalc.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265358979323846
#define TWO_PI (2 * PI)
#define D2R (PI / 180)
#define R2D (180 / PI)
// WGS-72, as the elements are made with
#define RE 6378.135
#define XKE 0.0743669161331734
#define J2 0.001082616
#define J3 (-0.00000253881)
#define J4 (-0.00000165597)
#define J3OJ2 (J3 / J2)
#define X2O3 (2.0 / 3)
#define VKMPS (RE * XKE / 60)
// WGS-84, for the place on the ground
#define A84 6378.137
#define E2 0.00669437999014
#define OMEGA 7.29211514670698e-5
#define C_KMS 299792.458

static double mod2pi(double x)
{
	x = fmod(x, TWO_PI);
	return x < 0 ? x + TWO_PI : x;
}

static bool sum_ok(const char *l)
{
	int n = 0;
	for (int i = 0; i < 68; i++)
		n += l[i] >= '0' && l[i] <= '9' ? l[i] - '0' : l[i] == '-';
	return l[68] == '0' + n % 10;
}

static bool number(const char *l, int from, int to, double *v)	// columns from, to: to isn't in it
{
	char b[24];
	const int n = to - from;
	memcpy(b, l + from, (size_t)n);
	b[n] = 0;
	char *end;
	*v = strtod(b, &end);
	while (*end == ' ')
		end++;
	return end != b && !*end && isfinite(*v);
}

static bool digits(const char *l, int from, int to, double *v)	// "0." before them; a blank is a 0
{
	double x = 0, by = 0.1;
	for (int i = from; i < to; i++, by /= 10) {
		const char c = l[i] == ' ' ? '0' : l[i];
		if (c < '0' || c > '9')
			return false;
		x += (c - '0') * by;
	}
	*v = x;
	return true;
}

static bool begin(sat_rec_t *s)
{
	const double ecco = s->ecco, inclo = s->inclo, argpo = s->argpo, bstar = s->bstar, eccsq = ecco * ecco, omeosq = 1 - eccsq;
	if (!(omeosq > 0))
		return false;
	const double rteosq = sqrt(omeosq), cosio = cos(inclo), cosio2 = cosio * cosio, sinio = sin(inclo);
	const double ak = pow(XKE / s->no, X2O3), d1 = 0.75 * J2 * (3 * cosio2 - 1) / (rteosq * omeosq);
	double dl = d1 / (ak * ak);
	const double adel = ak * (1 - dl * dl - dl * (1.0 / 3 + 134 * dl * dl / 81));
	dl = d1 / (adel * adel);
	const double no = s->no / (1 + dl), ao = pow(XKE / no, X2O3), po = ao * omeosq, con42 = 1 - 5 * cosio2,
		     con41 = -con42 - cosio2 - cosio2, posq = po * po, rp = ao * (1 - ecco);
	s->period = TWO_PI / no;
	s->deep = s->period >= 225;
	if (s->deep)
		return true;
	if (!(no > 0) || !isfinite(ao))
		return false;
	s->isimp = rp < 220 / RE + 1;
	double sfour = 78 / RE + 1, qzms24 = pow((120.0 - 78) / RE, 4);
	const double perige = (rp - 1) * RE;
	if (perige < 156) {
		sfour = perige < 98 ? 20 : perige - 78;
		qzms24 = pow((120 - sfour) / RE, 4);
		sfour = sfour / RE + 1;
	}
	const double pinvsq = 1 / posq, tsi = 1 / (ao - sfour), eta = ao * ecco * tsi, etasq = eta * eta, eeta = ecco * eta,
		     psisq = fabs(1 - etasq), coef = qzms24 * pow(tsi, 4), coef1 = coef / pow(psisq, 3.5);
	const double cc2 = coef1 * no * (ao * (1 + 1.5 * etasq + eeta * (4 + etasq)) +
					 0.375 * J2 * tsi / psisq * con41 * (8 + 3 * etasq * (8 + etasq)));
	const double cc1 = bstar * cc2, cc3 = ecco > 1e-4 ? -2 * coef * tsi * J3OJ2 * no * sinio / ecco : 0, x1mth2 = 1 - cosio2;
	s->cc4 = 2 * no * coef1 * ao * omeosq *
		 (eta * (2 + 0.5 * etasq) + ecco * (0.5 + 2 * etasq) -
		  J2 * tsi / (ao * psisq) * (-3 * con41 * (1 - 2 * eeta + etasq * (1.5 - 0.5 * eeta)) +
					     0.75 * x1mth2 * (2 * etasq - eeta * (1 + etasq)) * cos(2 * argpo)));
	s->cc5 = 2 * coef1 * ao * omeosq * (1 + 2.75 * (etasq + eeta) + eeta * etasq);
	const double cosio4 = cosio2 * cosio2, temp1 = 1.5 * J2 * pinvsq * no, temp2 = 0.5 * temp1 * J2 * pinvsq,
		     temp3 = -0.46875 * J4 * pinvsq * pinvsq * no;
	s->mdot = no + 0.5 * temp1 * rteosq * con41 + 0.0625 * temp2 * rteosq * (13 - 78 * cosio2 + 137 * cosio4);
	s->argpdot = -0.5 * temp1 * con42 + 0.0625 * temp2 * (7 - 114 * cosio2 + 395 * cosio4) + temp3 * (3 - 36 * cosio2 + 49 * cosio4);
	const double xhdot1 = -temp1 * cosio;
	s->nodedot = xhdot1 + (0.5 * temp2 * (4 - 19 * cosio2) + 2 * temp3 * (3 - 7 * cosio2)) * cosio;
	s->omgcof = bstar * cc3 * cos(argpo);
	s->xmcof = ecco > 1e-4 ? -X2O3 * coef * bstar / eeta : 0;
	s->nodecf = 3.5 * omeosq * xhdot1 * cc1;
	s->t2cof = 1.5 * cc1;
	s->xlcof = -0.25 * J3OJ2 * sinio * (3 + 5 * cosio) / (fabs(cosio + 1) > 1.5e-12 ? 1 + cosio : 1.5e-12);
	s->aycof = -0.5 * J3OJ2 * sinio;
	s->delmo = pow(1 + eta * cos(s->mo), 3);
	s->sinmao = sin(s->mo);
	s->x7thm1 = 7 * cosio2 - 1;
	s->d2 = s->d3 = s->d4 = s->t3cof = s->t4cof = s->t5cof = 0;
	if (!s->isimp) {
		const double cc1sq = cc1 * cc1;
		s->d2 = 4 * ao * tsi * cc1sq;
		const double temp = s->d2 * tsi * cc1 / 3;
		s->d3 = (17 * ao + sfour) * temp;
		s->d4 = 0.5 * temp * ao * tsi * (221 * ao + 31 * sfour) * cc1;
		s->t3cof = s->d2 + 2 * cc1sq;
		s->t4cof = 0.25 * (3 * s->d3 + cc1 * (12 * s->d2 + 10 * cc1sq));
		s->t5cof = 0.2 * (3 * s->d4 + 12 * cc1 * s->d3 + 6 * s->d2 * s->d2 + 15 * cc1sq * (2 * s->d2 + cc1sq));
	}
	s->nou = no;
	s->ao = ao;
	s->sinio = sinio;
	s->cosio = cosio;
	s->con41 = con41;
	s->x1mth2 = x1mth2;
	s->cc1 = cc1;
	s->eta = eta;
	return isfinite(s->mdot) && isfinite(s->nodedot) && isfinite(cc1);
}

bool sat_read(const char *l1, const char *l2, sat_rec_t *s)
{
	memset(s, 0, sizeof(*s));
	if (strlen(l1) != 69 || strlen(l2) != 69 || l1[0] != '1' || l1[1] != ' ' || l2[0] != '2' || l2[1] != ' ' || memcmp(l1 + 2, l2 + 2, 5) ||
	    !sum_ok(l1) || !sum_ok(l2))
		return false;
	double id, yy, days, mant, ex = 0, incl, node, argp, anom, revs;
	if (!number(l1, 2, 7, &id) || !number(l1, 18, 20, &yy) || !number(l1, 20, 32, &days) || !digits(l1, 54, 59, &mant) ||
	    !number(l2, 8, 16, &incl) || !number(l2, 17, 25, &node) || !digits(l2, 26, 33, &s->ecco) || !number(l2, 34, 42, &argp) ||
	    !number(l2, 43, 51, &anom) || !number(l2, 52, 63, &revs))
		return false;
	(void)number(l1, 59, 61, &ex);
	if (days < 1 || days >= 367 || incl < 0 || incl > 180 || node < 0 || node > 360 || argp < 0 || argp > 360 || anom < 0 || anom > 360 ||
	    revs <= 0 || revs >= 18 || id < 1 || yy < 0)
		return false;
	s->norad = (uint32_t)id;
	s->bstar = (l1[53] == '-' ? -mant : mant) * pow(10, ex);
	s->inclo = incl * D2R;
	s->nodeo = node * D2R;
	s->argpo = argp * D2R;
	s->mo = anom * D2R;
	s->no = revs * TWO_PI / 1440;			// radians a minute
	const int y = (int)yy < 57 ? 2000 + (int)yy : 1900 + (int)yy;
	int d = (y - 1970) * 365 + (y - 1969) / 4;	// (between 1957 and 2056 every fourth year is a leap year)
	if (y < 1970)
		d = (y - 1970) * 365 - (1972 - y) / 4;
	s->epoch = d * 86400.0 + (days - 1) * 86400.0;
	return begin(s);
}

// Its sine and cosine once an angle has grown by that little (some hundredths at the most). The P4 has no hardware for doubles: a
// sine of one takes it as long as fifty of its products
static void nudge(double *sine, double *cosine, double by)
{
	const double b = by * by, sb = by * (1 - b / 6 * (1 - b / 20 * (1 - b / 42))), cb = 1 - b / 2 * (1 - b / 12 * (1 - b / 30));
	const double was = *sine;
	*sine = was * cb + *cosine * sb;
	*cosine = *cosine * cb - was * sb;
}

static bool sgp4(const sat_rec_t *s, double t, double r[3], double v[3])	// t: minutes from the epoch. v NULL: not wanted
{
	if (s->deep)
		return false;
	const double xmdf = s->mo + s->mdot * t, argpdf = s->argpo + s->argpdot * t, nodedf = s->nodeo + s->nodedot * t, t2 = t * t;
	double argpm = argpdf, mm = xmdf, nodem = nodedf + s->nodecf * t2;
	double tempa = 1 - s->cc1 * t, tempe = s->bstar * s->cc4 * t, templ = s->t2cof * t2;
	if (!s->isimp) {
		const double delomg = s->omgcof * t, delmtemp = 1 + s->eta * cos(xmdf),
			     delm = s->xmcof * (delmtemp * delmtemp * delmtemp - s->delmo), temp = delomg + delm, t3 = t2 * t, t4 = t3 * t;
		mm = xmdf + temp;
		argpm = argpdf - temp;
		tempa = tempa - s->d2 * t2 - s->d3 * t3 - s->d4 * t4;
		tempe = tempe + s->bstar * s->cc5 * (sin(mm) - s->sinmao);
		templ = templ + s->t3cof * t3 + t4 * (s->t4cof + t * s->t5cof);
	}
	double em = s->ecco;
	const double am = s->ao * tempa * tempa;
	em -= tempe;
	if (!(em < 1) || !(em >= -0.001) || !(am > 0))
		return false;
	const double rootam = sqrt(am), nm = XKE / (am * rootam);
	if (em < 1e-6)
		em = 1e-6;
	mm += s->nou * templ;
	double xlm = mm + argpm + nodem;
	nodem = mod2pi(nodem);
	argpm = mod2pi(argpm);
	xlm = mod2pi(xlm);
	mm = mod2pi(xlm - argpm - nodem);
	const double sinip = s->sinio, cosip = s->cosio, axnl = em * cos(argpm);
	double temp = 1 / (am * (1 - em * em));
	const double aynl = em * sin(argpm) + temp * s->aycof, xl = mm + argpm + nodem + temp * s->xlcof * axnl, u = mod2pi(xl - nodem);
	double eo1 = u, tem5 = 9999.9, sineo1 = 0, coseo1 = 0;
	for (int k = 0; k < 10 && fabs(tem5) >= 1e-12; k++) {
		if (fabs(tem5) < 0.03) {
			nudge(&sineo1, &coseo1, tem5);
		} else {
			sineo1 = sin(eo1);
			coseo1 = cos(eo1);
		}
		tem5 = (u - aynl * coseo1 + axnl * sineo1 - eo1) / (1 - coseo1 * axnl - sineo1 * aynl);
		if (fabs(tem5) >= 0.95)
			tem5 = tem5 > 0 ? 0.95 : -0.95;
		eo1 += tem5;
	}
	const double ecose = axnl * coseo1 + aynl * sineo1, esine = axnl * sineo1 - aynl * coseo1, el2 = axnl * axnl + aynl * aynl,
		     pl = am * (1 - el2);
	if (!(pl >= 0))
		return false;
	const double rl = am * (1 - ecose), betal = sqrt(1 - el2);
	temp = esine / (1 + betal);
	const double sinu = am / rl * (sineo1 - aynl - axnl * temp), cosu = am / rl * (coseo1 - axnl + aynl * temp);
	const double sin2u = (cosu + cosu) * sinu, cos2u = 1 - 2 * sinu * sinu;
	temp = 1 / pl;
	const double temp1 = 0.5 * J2 * temp, temp2 = temp1 * temp;
	const double mrt = rl * (1 - 1.5 * temp2 * betal * s->con41) + 0.5 * temp1 * s->x1mth2 * cos2u;
	if (!(mrt >= 1))
		return false;
	double sinsu = sinu, cossu = cosu, sini = sinip, cosi = cosip;
	nudge(&sinsu, &cossu, -0.25 * temp2 * s->x7thm1 * sin2u);
	nudge(&sini, &cosi, 1.5 * temp2 * cosip * sinip * cos2u);
	const double xnode = nodem + 1.5 * temp2 * cosip * sin2u, snod = sin(xnode), cnod = cos(xnode);
	const double xmx = -snod * cosi, xmy = cnod * cosi, ux = xmx * sinsu + cnod * cossu, uy = xmy * sinsu + snod * cossu, uz = sini * sinsu,
		     m = mrt * RE;
	r[0] = m * ux;
	r[1] = m * uy;
	r[2] = m * uz;
	if (!v)
		return true;
	const double rdotl = rootam * esine / rl, rvdotl = sqrt(pl) / rl, mvt = rdotl - nm * temp1 * s->x1mth2 * sin2u / XKE,
		     rvdot = rvdotl + nm * temp1 * (s->x1mth2 * cos2u + 1.5 * s->con41) / XKE, vx = xmx * cossu - cnod * sinsu,
		     vy = xmy * cossu - snod * sinsu, vz = sini * cossu;
	v[0] = (mvt * ux + rvdot * vx) * VKMPS;
	v[1] = (mvt * uy + rvdot * vy) * VKMPS;
	v[2] = (mvt * uz + rvdot * vz) * VKMPS;
	return true;
}

bool sat_rv(const sat_rec_t *s, double minutes, double r[3], double v[3]) { return sgp4(s, minutes, r, v); }	// (for the tests)

void sat_place(sat_place_t *p, double lat, double lon, double alt_m)
{
	const double phi = lat * D2R, lam = lon * D2R, h = alt_m / 1000;
	p->sp = sin(phi);
	p->cp = cos(phi);
	p->sl = sin(lam);
	p->cl = cos(lam);
	const double c = 1 / sqrt(1 - E2 * p->sp * p->sp);
	p->x = (A84 * c + h) * p->cp * p->cl;
	p->y = (A84 * c + h) * p->cp * p->sl;
	p->z = (A84 * c * (1 - E2) + h) * p->sp;
}

// The Sun's way from here to a hundredth of a degree, and the Earth's shadow as straight as a pipe: within seconds of where it
// really ends, for these
static bool in_sunlight(const double r[3], double jd)
{
	const double t = (jd - 2451545) / 36525, m = (357.5291092 + 35999.05034 * t) * D2R,
		     lam = (280.460 + 36000.771 * t + 1.914666471 * sin(m) + 0.019994643 * sin(2 * m)) * D2R,
		     eps = (23.439291 - 0.0130042 * t) * D2R, x = cos(lam), y = cos(eps) * sin(lam), z = sin(eps) * sin(lam),
		     d = r[0] * x + r[1] * y + r[2] * z;
	if (d >= 0)
		return true;
	const double px = r[0] - d * x, py = r[1] - d * y, pz = r[2] - d * z;
	return px * px + py * py + pz * pz > RE * RE;
}

static double julian(double t) { return t / 86400.0 + 2440587.5; }
static double sidereal(double t)	// Greenwich's mean time by the stars, as an angle
{
	const double c = (julian(t) - 2451545) / 36525;
	return fmod(-6.2e-6 * c * c * c + 0.093104 * c * c + (876600.0 * 3600 + 8640184.812866) * c + 67310.54841, 86400) / 240 * D2R;
}

bool sat_look(const sat_rec_t *s, const sat_place_t *o, double t, sat_look_t *l)
{
	double r[3], v[3];
	if (!sgp4(s, (t - s->epoch) / 60.0, r, v))
		return false;
	const double g = sidereal(t), cg = cos(g), sg = sin(g), xe = cg * r[0] + sg * r[1], ye = -sg * r[0] + cg * r[1], ze = r[2],
		     vxe = cg * v[0] + sg * v[1] + OMEGA * ye, vye = -sg * v[0] + cg * v[1] - OMEGA * xe, vze = v[2];
	const double rx = xe - o->x, ry = ye - o->y, rz = ze - o->z, rng = sqrt(rx * rx + ry * ry + rz * rz);
	const double south = o->sp * o->cl * rx + o->sp * o->sl * ry - o->cp * rz, east = -o->sl * rx + o->cl * ry,
		     up = o->cp * o->cl * rx + o->cp * o->sl * ry + o->sp * rz;
	double az = atan2(east, -south) * R2D, e = up / rng;
	e = e < -1 ? -1 : e > 1 ? 1 : e;
	l->az = (float)(az < 0 ? az + 360 : az);
	l->el = (float)(asin(e) * R2D);
	l->range = (float)rng;
	l->rate = (float)((rx * vxe + ry * vye + rz * vze) / rng);
	l->lit = in_sunlight(r, julian(t));
	return true;
}

// ---- When it passes -----------------------------------------------------------------------------------------------
// Looked for with an orbit that is only about right, an ellipse that turns, in numbers the P4 has the hardware for; and what that
// finds is made exact with the model itself, a few looks for each pass
typedef struct {
	double from;			// seconds since 1970: the angles are the ones then, and what they change by in a minute
	float m, m1, m2, w, w1, n, n1, a, e, si, ci;
	float ux, uy, uz, x, y, z;	// up, and the place, in radii of the Earth
} rough_t;

static void rough_of(rough_t *q, const sat_rec_t *s, const sat_place_t *o, double from)
{
	const double t = (from - s->epoch) / 60, t2 = t * t, t3 = t2 * t, tempa = 1 - s->cc1 * t - s->d2 * t2 - s->d3 * t3 - s->d4 * t2 * t2,
		     drag = s->t2cof * t2 + s->t3cof * t3 + t2 * t2 * (s->t4cof + t * s->t5cof),
		     drag1 = 2 * s->t2cof * t + 3 * s->t3cof * t2 + 4 * s->t4cof * t3 + 5 * s->t5cof * t2 * t2;
	q->from = from;
	q->m = (float)mod2pi(s->mo + s->mdot * t + s->nou * drag);
	q->m1 = (float)(s->mdot + s->nou * drag1);
	q->m2 = (float)(s->nou * s->t2cof);
	q->w = (float)mod2pi(s->argpo + s->argpdot * t);
	q->w1 = (float)s->argpdot;
	q->n = (float)mod2pi(s->nodeo + s->nodedot * t + s->nodecf * t2 - sidereal(from));	// (from Greenwich)
	q->n1 = (float)(s->nodedot + 2 * s->nodecf * t - OMEGA * 60);
	const double e = s->ecco - s->bstar * s->cc4 * t;
	q->a = (float)(s->ao * tempa * tempa);
	q->e = (float)(e > 0 ? e : 0);
	q->si = (float)s->sinio;
	q->ci = (float)s->cosio;
	q->ux = (float)(o->cp * o->cl);
	q->uy = (float)(o->cp * o->sl);
	q->uz = (float)o->sp;
	q->x = (float)(o->x / RE);
	q->y = (float)(o->y / RE);
	q->z = (float)(o->z / RE);
}

static float rough(const rough_t *q, double at)	// degrees over the horizon, to one or so
{
	const float t = (float)(at - q->from) / 60, m = fmodf(q->m + (q->m1 + q->m2 * t) * t, (float)TWO_PI), w = q->w + q->w1 * t, n = q->n + q->n1 * t;
	float e = m + q->e * sinf(m);
	for (int k = 0; k < (q->e > 0.02f ? 5 : 1); k++)
		e -= (e - q->e * sinf(e) - m) / (1 - q->e * cosf(e));
	const float se = sinf(e), ce = cosf(e), px = q->a * (ce - q->e), py = q->a * sqrtf(1 - q->e * q->e) * se;	// in its own plane
	const float cw = cosf(w), sw = sinf(w), cn = cosf(n), sn = sinf(n), u = px * cw - py * sw, v = (px * sw + py * cw);
	const float x = u * cn - v * q->ci * sn - q->x, y = u * sn + v * q->ci * cn - q->y, z = v * q->si - q->z;
	const float up = (x * q->ux + y * q->uy + z * q->uz) / sqrtf(x * x + y * y + z * z);
	return asinf(up < -1 ? -1 : up > 1 ? 1 : up) * (float)R2D;
}

static double exact(const sat_rec_t *s, const sat_place_t *o, double t)	// the sine of its height: all that is needed on the way
{
	double r[3];
	if (!sgp4(s, (t - s->epoch) / 60.0, r, NULL))
		return NAN;
	const double g = sidereal(t), cg = cos(g), sg = sin(g), x = cg * r[0] + sg * r[1] - o->x, y = -sg * r[0] + cg * r[1] - o->y, z = r[2] - o->z;
	return (o->cp * o->cl * x + o->cp * o->sl * y + o->sp * z) / sqrt(x * x + y * y + z * z);
}

// Where it crosses the horizon, on the way from a moment when it is over it to one when it is under it
static double crossing(const sat_rec_t *s, const sat_place_t *o, const rough_t *q, double over, double under)
{
	double a = over, b = under;
	for (int i = 0; i < 12; i++) {
		const double m = (a + b) / 2;
		if (rough(q, m) > 0)
			a = m;
		else
			b = m;
	}
	double t = (a + b) / 2;
	const double way = (under > over ? 8 : -8), k = (double)(rough(q, t + way) - rough(q, t - way)) * D2R / (2 * way);	// how fast it goes there
	for (int i = 0; i < 4 && fabs(k) > 1e-5; i++) {
		const double by = exact(s, o, t) / k;
		if (!(fabs(by) < 60))
			break;
		t -= by;
		if (fabs(by) < 0.2)
			return t;
	}
	for (a = over, b = under; fabs(b - a) > 0.3;) {		// (one that only just comes up goes too flat for that)
		const double m = (a + b) / 2;
		if (exact(s, o, m) > 0)
			a = m;
		else
			b = m;
	}
	return (a + b) / 2;
}

#define NEAR_S 60.0			// a step while it is near the horizon, or over it
#define TURN_S 13500.0			// the longest way round of those worked out: no pass takes that long
#define OFF 3.0f			// degrees: so far off the rough one may be, and more
bool sat_pass(const sat_rec_t *s, const sat_place_t *p, double t, double until, float min_el, sat_pass_t *ps)
{
	rough_t q;
	sat_look_t l;
	if (s->deep || !sat_look(s, p, t, &l))
		return false;
	rough_of(&q, s, p, t);
	double t0 = t;
	float e0 = rough(&q, t);
	while (e0 > -OFF && t - t0 < TURN_S) {	// it is up: back to before it rose
		t0 -= NEAR_S;
		e0 = rough(&q, t0);
	}
	// Far down it can't be up again sooner than its way round lets it: a degree of that brings it a degree nearer the horizon at
	// the most. So the steps are long there
	const double degree = s->period / 6 * pow(1 - s->ecco * s->ecco, 1.5) / ((1 + s->ecco) * (1 + s->ecco));	// seconds, where it is quickest
	double t1 = t0;
	float e1 = e0;
	while (t1 < until || e1 > -OFF - 1) {	// (one that is still up then began before)
		const double far = e1 < 0 ? ((double)-e1 - 8) * degree * 0.6 : 0, t2 = t1 + (far < NEAR_S ? NEAR_S : far > 1200 ? 1200 : far);
		const float e2 = rough(&q, t2);
		if (!isfinite(e2))
			return false;
		if (e1 > -OFF - 1 && e1 >= e0 && e1 >= e2) {	// its top is between t0 and t2: about where, by the golden section
			const double g = 0.6180339887;
			double a = t0, b = t2, x = b - g * (b - a), y = a + g * (b - a);
			float ex = rough(&q, x), ey = rough(&q, y);
			while (b - a > 2) {
				if (ex < ey) {
					a = x, x = y, ex = ey;
					y = a + g * (b - a);
					ey = rough(&q, y);
				} else {
					b = y, y = x, ey = ex;
					x = b - g * (b - a);
					ex = rough(&q, x);
				}
			}
			double top_t = (a + b) / 2;
			if (ex > -OFF && ex > min_el - OFF) {
				// ... and where exactly, as near its top the sine of its height is as good as a parabola
				double wide = 16;
				for (int i = 0; i < 8; i++) {
					const double h0 = exact(s, p, top_t - wide), h1 = exact(s, p, top_t), h2 = exact(s, p, top_t + wide), bend = h0 - 2 * h1 + h2;
					if (!isfinite(bend))
						return false;		// (it has come down)
					const double by = bend < 0 ? wide * (h0 - h2) / (2 * bend) : h2 > h0 ? wide : -wide;
					top_t += fabs(by) > 2 * wide ? copysign(2 * wide, by) : by;
					if (fabs(by) < wide && wide < 8)
						break;
					wide = fabs(by) < wide ? 4 : wide;
				}
				(void)sat_look(s, p, top_t, &l);
				if (l.el > 0 && l.el >= min_el) {
					const sat_look_t top = l;
					double rise = top_t, set = top_t;
					do rise -= NEAR_S; while (rough(&q, rise) > -OFF && top_t - rise < TURN_S);
					do set += NEAR_S; while (rough(&q, set) > -OFF && set - top_t < TURN_S);
					rise = crossing(s, p, &q, top_t, rise);
					set = crossing(s, p, &q, top_t, set);
					if (rise >= until)
						return false;
					if (set > t) {
						ps->aos = rise;
						ps->tca = top_t;
						ps->los = set;
						ps->top = top.el;
						ps->az1 = top.az;
						ps->range = top.range;
						ps->lit = top.lit;
						(void)sat_look(s, p, rise, &l);
						ps->az0 = l.az;
						(void)sat_look(s, p, set, &l);
						ps->az2 = l.az;
						return true;
					}
				}
			}
		}
		t0 = t1, e0 = e1;
		t1 = t2, e1 = e2;
	}
	return false;
}

float sat_rough(const sat_rec_t *s, const sat_place_t *p, double from, double t)	// (for the tests)
{
	rough_t q;
	rough_of(&q, s, p, from);
	return rough(&q, t);
}

double sat_doppler(double hz, float rate, bool up)
{
	return floor(hz * (up ? 1 + (double)rate / C_KMS : 1 - (double)rate / C_KMS) + 0.5);
}

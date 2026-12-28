// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
#include "front.h"
#include <stdio.h>
bool ads_in_order(void);
int main(void)
{
	static const struct { const char *host; bool ad; } t[] = { { "doubleclick.net", true }, { "ad.nz.doubleclick.net", true }, { "AD.DoubleClick.net", true },
		{ "notdoubleclick.net", false }, { "doubleclick.net.example.com", false }, { "example.com", false }, { "net", false }, { "", false }, { "2mdn.net", true },
		{ "zqtk.net", true }, { "a.zqtk.net", true }, { "www.google.com", false }, { "www.google-analytics.com", true }, { "github.io", false } };
	int bad = !ads_in_order();
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		if (ads_from(t[i].host) != t[i].ad)
			printf("%s: %d\n", t[i].host, !t[i].ad), bad++;
	printf("ads: %zu checks, %d wrong\n", sizeof(t) / sizeof(t[0]) + 1, bad);
	return bad != 0;
}

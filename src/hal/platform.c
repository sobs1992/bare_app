#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "core/util.h"

extern const struct platform platform_oga, platform_ogu, platform_pc, platform_pc_mem,
	platform_pc_wide, platform_pc_bt;

static const struct platform *const platforms[] = {
#ifdef CONFIG_PLATFORM_OGA
	&platform_oga,
#endif
#ifdef CONFIG_PLATFORM_OGU
	&platform_ogu,
#endif
#ifdef CONFIG_PLATFORM_PC
	&platform_pc,
	&platform_pc_mem,
	&platform_pc_wide,
#ifdef CONFIG_BLUETOOTH_BLUEZ
	&platform_pc_bt,
#endif
#endif
};

static char model[64];

/* /proc/device-tree/compatible is a list of NUL-terminated strings */
static const struct platform *probe_dt(void)
{
	char buf[512];
	FILE *f = fopen("/proc/device-tree/compatible", "r");
	size_t n, i, j;
	const char *s;

	if (!f)
		return NULL;
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = '\0';
	for (s = buf; s < buf + n; s += strlen(s) + 1)
		for (i = 0; i < ARRAY_SIZE(platforms); i++)
			for (j = 0; platforms[i]->compatible && platforms[i]->compatible[j]; j++)
				if (!strcmp(s, platforms[i]->compatible[j])) {
					LOGI("platform", "matched \"%s\"", s);
					return platforms[i];
				}
	return NULL;
}

const struct platform *platform_probe(const char *name)
{
	const struct platform *p = NULL;
	size_t i;

	read_text_file("/proc/device-tree/model", model, sizeof(model));
#ifdef CONFIG_PLATFORM_PC
	/* the PC's: a made-up model for the tests (a long one, B-1's review) */
	if (name && !strncmp(name, "pc", 2) && getenv("BARE_APP_SIM_MODEL"))
		snprintf(model, sizeof(model), "%s", getenv("BARE_APP_SIM_MODEL"));
#endif
	if (name) {
		for (i = 0; i < ARRAY_SIZE(platforms); i++)
			if (!strcmp(platforms[i]->name, name))
				p = platforms[i];
		if (!p)
			LOGE("platform", "unknown platform \"%s\"", name);
		return p;
	}
	p = probe_dt();
#ifdef CONFIG_PLATFORM_PC
	if (!p)
		p = &platform_pc;
#endif
	if (!p)
		LOGE("platform", "this board is not supported by this build (see -l)");
	return p;
}

void platform_list(void)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(platforms); i++)
		printf("%s\n", platforms[i]->name);
}

const char *platform_opt(const struct platform *pf, const char *key)
{
	size_t len = strlen(key);

	for (const char *const *o = pf ? pf->game_opts : NULL; o && *o; o++)
		if (!strncmp(*o, key, len) && (*o)[len] == '=')
			return *o + len + 1;
	return NULL;
}

const char *platform_model(void)
{
	return model;
}

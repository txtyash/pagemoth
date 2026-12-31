/* The looks beside glass: "ukiyo-e" dresses the chrome as a woodblock print. */
#include "pagemoth.h"
#include <string.h>

const char *const style_names[STYLES] = {"glass", "ukiyo-e"};

int style_find(const char *name)
{
	for (int i = 0; i < STYLES; i++) if (!strcmp(name, style_names[i])) return i;
	return -1;
}

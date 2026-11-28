/*
 * The editor's encodings (services/files.c files_text_encoding()) of files:
 * "utf8 FILE", "cp1251 FILE" or "other FILE" a line each, for
 * tests/text_enc.py (its corpus in every encoding: B-2's review 5).
 */
#include <stdio.h>
#include <stdlib.h>

#include "services/files.h"

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		FILE *f = fopen(argv[i], "rb");
		static char buf[1 << 20];
		size_t n;
		enum files_text_enc e;

		if (!f) {
			perror(argv[i]);
			return 2;
		}
		n = fread(buf, 1, sizeof(buf), f);
		fclose(f);
		e = files_text_encoding(buf, n);
		printf("%s %s\n", e == FILES_TEXT_UTF8 ? "utf8" : e == FILES_TEXT_CP1251 ? "cp1251" : "other", argv[i]);
	}
	return 0;
}

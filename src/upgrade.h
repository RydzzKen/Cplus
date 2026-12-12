#ifndef CPLUS_UPGRADE_H
#define CPLUS_UPGRADE_H

/* `cplus upgrade`: perbarui interpreter, terpisah dari `cplus update` yang
 * hanya memperbarui modul registry. argv[0] adalah "upgrade". */
int upgrade_run(int argc, char **argv, const char *argv0);

#endif

#ifndef CPLUS_PACKAGE_H
#define CPLUS_PACKAGE_H

int package_install(const char *name);
int package_update(int name_count, char *const names[], int yes, int force);

#endif

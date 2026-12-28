#ifndef CPLUS_PACKAGE_H
#define CPLUS_PACKAGE_H

int package_install(const char *name, int no_deps);
int package_uninstall(int name_count, char *const names[], int yes);
int package_update(int name_count, char *const names[], int yes, int force);
int package_list(int available);
int package_search(const char *term);
int package_show(int name_count, char *const names[]);

#endif

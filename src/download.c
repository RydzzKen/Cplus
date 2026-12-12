#include "download.h"
#include "sysutil.h"

#include <stdio.h>
#include <string.h>
#include <errno.h>

#ifdef HAVE_CURL
#include <curl/curl.h>

static size_t write_file(void *ptr, size_t size, size_t nmemb, void *userdata) {
    size_t total = size * nmemb;
    return fwrite(ptr, 1, total, (FILE *)userdata);
}
#endif

int cp_download(const char *url, const char *dest, char *err, size_t errcap) {
    if (err && errcap) err[0] = '\0';

#ifdef HAVE_CURL
    static int curl_ready = 0;
    if (!curl_ready) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        curl_ready = 1;
    }
    CURL *curl = curl_easy_init();
    if (!curl) {
        if (err) snprintf(err, errcap, "could not initialize libcurl");
        return 0;
    }
    FILE *f = fopen(dest, "wb");
    if (!f) {
        if (err) snprintf(err, errcap, "cannot create '%s': %s", dest, strerror(errno));
        curl_easy_cleanup(curl);
        return 0;
    }
    char detail[CURL_ERROR_SIZE];
    detail[0] = '\0';
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 300L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_file);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, f);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, detail);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "cplus-upgrade");
    CURLcode rc = curl_easy_perform(curl);
    int close_ok = fclose(f) == 0;
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        remove(dest);
        if (err)
            snprintf(err, errcap, "%s", detail[0] ? detail : curl_easy_strerror(rc));
        return 0;
    }
    if (!close_ok) {
        remove(dest);
        if (err) snprintf(err, errcap, "could not write '%s'", dest);
        return 0;
    }
    return 1;
#else
    {
        char *curl[] = { "curl", "--fail", "--location", "--silent", "--show-error",
                         "--retry", "2", "--output", (char *)dest, (char *)url, NULL };
        if (sys_run(curl)) return 1;
    }
    {
        char *wget[] = { "wget", "--quiet", "--output-document", (char *)dest,
                         (char *)url, NULL };
        if (sys_run(wget)) return 1;
    }
    remove(dest);
    if (err)
        snprintf(err, errcap,
                 "curl or wget is required to download C+ (or rebuild with libcurl)");
    return 0;
#endif
}

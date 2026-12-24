/*
 * Save a machine to a file and load it into a new one, for the qtests of the
 * Mac devices.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef MAC_STATE_QTEST_H
#define MAC_STATE_QTEST_H

#include "qobject/qdict.h"
#include "libqtest.h"

/* True if the migration in progress completed, false if it failed. */
static inline bool wait_migration(QTestState *qts)
{
    for (;;) {
        QDict *rsp = qtest_qmp_assert_success_ref(
            qts, "{ 'execute': 'query-migrate' }");
        const char *status = qdict_get_try_str(rsp, "status");
        bool ok = status && !strcmp(status, "completed");
        bool done = ok || (status && !strcmp(status, "failed"));

        qobject_unref(rsp);
        if (done) {
            return ok;
        }
        g_usleep(10000);
    }
}

static inline void save_machine(QTestState *qts, const char *path)
{
    g_autofree char *uri = g_strdup_printf("file:%s", path);

    qtest_qmp_assert_success(qts, "{ 'execute': 'migrate',"
                             "  'arguments': { 'uri': %s } }", uri);
    g_assert_true(wait_migration(qts));
}

/* A new machine from @args with @path loaded, or NULL if it was refused. */
static inline QTestState *load_machine(const char *args, const char *path)
{
    g_autofree char *uri = g_strdup_printf("file:%s", path);
    QTestState *qts = qtest_initf("%s -incoming defer", args);

    qtest_qmp_assert_success(qts, "{ 'execute': 'migrate-incoming',"
                             "  'arguments': { 'uri': %s,"
                             "                 'exit-on-error': false } }",
                             uri);
    if (!wait_migration(qts)) {
        qtest_quit(qts);
        return NULL;
    }
    return qts;
}

static inline char *temp_file(void)
{
    char *path = NULL;
    int fd = g_file_open_tmp("qtest-state-XXXXXX", &path, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    return path;
}

#endif

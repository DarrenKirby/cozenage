/*
 * 'src/base-lib/system_lib.c'
 * This file is part of Cozenage - https://github.com/DarrenKirby/cozenage
 * Copyright © 2025 - 2026 Darren Kirby <darren@dragonbyte.ca>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */


#include "cell.h"
#include "config.h"
#include "load_library.h"
#include "main.h"
#include "port_io.h"
#include "ports.h"
#include "types.h"
#include "vectors.h"

#include <errno.h>
#include <gc/gc.h>
#include <grp.h>
#include <inttypes.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#ifdef  __linux__
#include <sys/sysinfo.h>   /* For uptime (sysinfo) */
#include <sys/wait.h>      /* For system (waitpid) */
#else
#include <sys/sysctl.h>
#endif

#if defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
#include <sys/param.h>
#include <sys/types.h>
#include <sys/wait.h>      /* For system (waitpid) */
#include <vm/vm_param.h>
#endif

#define ONE_DAY     86400
#define ONE_HOUR    3600
#define ONE_MINUTE  60
#define LOADS_SCALE 65536.0
/* For the human-readable string: "up 13 days 11:14". */
#define UPTIME_BUF_SIZE 256

#define GROUP_MAX 32
#define EXECL_ERROR 127


extern char **environ;


/* (get-pid)
 * Returns the process ID of the calling process. */
static Cell* system_get_pid( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-pid");
    if (err) { return err; }

    return make_cell_integer(getpid());
}


/* (get-ppid)
 * Returns the process ID of the parent of the calling process. */
static Cell* system_get_ppid( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-ppid");
    if (err) { return err; }

    return make_cell_integer(getppid());
}


/* (get-env-var string)
 * Returns the value of environmental variable 'string', or else
 * #false if the variable is unset. */
static Cell* system_get_env_var( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = check_arg_types(a, CELL_STRING, "get-env-var");
    if (err) { return err; }
    err = CHECK_ARITY_EXACT(a, 1, "get-env-var");
    if (err) { return err; }

    const char *env = getenv(a->cell[0]->str);
    if (env == NULL) {
        return False_Obj;
    }
    const char* var_string = GC_strdup(env);
    return make_cell_string(var_string);
}


/* (get-env-vars)
 * Returns an alist of all var=val pairs in the running process' environment. */
static Cell* system_get_env_vars( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-env-vars");
    if (err) { return err; }

    /* Start with nil. */
    Cell* result = make_cell_nil();
    int len = 1;

    for (char **env = environ; *env != NULL; env++) {
        /* Make a copy so we don't mutate env. */
        char* var_string = GC_strdup(*env);

        const char *var = strtok(var_string, "=");
        if (var == NULL) {
            break;
        }

        const char *val = strtok(nullptr, "=");
        if (val == NULL) {
            break;
        }

        Cell* vr = make_cell_string(var);
        Cell* vl = make_cell_string(val);
        result = make_cell_pair(make_cell_pair(vr, vl), result);
        result->len = len;
        len++;
    }
    return result;
}


/* (get-home)
 * Returns the home directory of the current user as a string. */
static Cell* system_get_home( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-home");
    if (err) { return err; }

    return make_cell_string(getenv("HOME"));
}


/* (get-path)
 * Returns a list composed of each directory in the current user's path as a string.
 * The list is ordered as per the shell's search order. */
static Cell* system_get_path( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-path");
    if (err) { return err; }

    const char* path = GC_strdup(getenv("PATH"));
    Cell* result = make_cell_vector();

    Cell* p = builtin_open_input_string(e, make_sexpr_len1(make_cell_string(path)));
    char *line = nullptr;
    size_t n = 0;
    int err_r = 0;

    for (;;) {
        const ssize_t len = p->port->vtable->getdelim(
            &line, &n, ':', p, &err_r);

        if (len == R_EOF) { break; }

        if (len == R_ERR) {
            free(line);
            return make_cell_error(
                fmt_err("get-path: %s", err_r),
                FILE_ERR);
        }

        /* Don't need to include the colons. */
        if (len > 0 && line[len - 1] == ':') {
            line[len - 1] = '\0';
        }

        cell_add(result, make_cell_string(line));
    }
    return builtin_vector_to_list(e, make_sexpr_len1(result));
}


/* (get-uid)
 * (get-gid)
 * (get-euid)
 * (get-egid)
 * These procedures return the user id, group id,
 * effective user id, and effective group id of the
 * running process, respectively. */
static Cell* system_get_uid( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-uid");
    if (err) { return err; }
    return make_cell_integer(getuid());
}


static Cell* system_get_gid( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-gid");
    if (err) { return err; }
    return make_cell_integer(getgid());
}


static Cell* system_get_euid( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-euid");
    if (err) { return err; }
    return make_cell_integer(geteuid());
}


static Cell* system_get_egid( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-egid");
    if (err) { return err; }
    return make_cell_integer(getegid());
}


/* (set-uid! n)
 * (set-gid! n)
 * These functions set the user id or group id of the currently running process to the uid/gid indicated by n. They
 * return #true on success, or else return an OS error.  */
static Cell* system_set_uid( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 1, "set-uid!");
    if (err) { return err; }
    err = check_arg_types(a, CELL_INTEGER, "set-uid!");
    if (err) { return err; }

    const uid_t uid = a->cell[0]->integer_v;
    if (setuid(uid) != 0) {
        return make_cell_error(
            fmt_err("set-uid!: %s", strerror(errno)),
            OS_ERR);
    }
    return True_Obj;
}


static Cell* system_set_gid( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 1, "set-gid!");
    if (err) { return err; }
    err = check_arg_types(a, CELL_INTEGER, "set-gid!");
    if (err) { return err; }

    const uid_t uid = a->cell[0]->integer_v;
    if (setuid(uid) != 0) {
        return make_cell_error(fmt_err("set-gid!: %s",
            strerror(errno)),
            OS_ERR);
    }
    return True_Obj;
}


/* (get-username)
 * Returns the username associated with the uid of the running process,
 * or #false if it cannot be obtained. */
static Cell* system_get_username( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get_username");
    if (err) { return err; }

    const uid_t uid = geteuid();
    const struct passwd *pw = getpwuid(uid);

    if (pw) {
        return make_cell_string(pw->pw_name);
    }
    return False_Obj;
}

static int portable_getgrouplist(const char *user, const gid_t base_gid,
                                 gid_t *groups, int *n_groups)
{
#ifdef __APPLE__
    /* macOS getgrouplist takes int* for both base_gid and groups */
    int *i_groups = GC_malloc(sizeof(int) * (*n_groups));
    const int ret = getgrouplist(user, (int)base_gid, i_groups, n_groups);
    for (int i = 0; i < *n_groups; i++) {
        groups[i] = (gid_t)i_groups[i];
    }
    return ret;
#else
    /* Linux and FreeBSD both use gid_t* natively */
    return getgrouplist(user, base_gid, groups, n_groups);
#endif
}


/* (get-groups)
 * Returns an alist of (gid . "groupname") pairs for all groups
 * associated with the current process' euid. */
static Cell* system_get_groups( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-groups");
    if (err) { return err; }

    long max = sysconf(_SC_NGROUPS_MAX);
    if (max < 0) { max = GROUP_MAX; }

    int n_groups = (int)max;
    gid_t *groups = GC_malloc(sizeof(gid_t) * n_groups);

    const uid_t uid = geteuid();
    const struct passwd *pw = getpwuid(uid);
    if (!pw) {
        return make_cell_error(
            "get-groups: getpwuid() call failed",
            OS_ERR);
    }

    const int ret = portable_getgrouplist(pw->pw_name, pw->pw_gid, groups, &n_groups);
    if (ret == -1) {
        /* Nothing really to do here, as NGROUPS_MAX was used to set n_groups for the call.
         * BSD truncation: n_groups is "how many were stored"
         * glibc: n_groups is "required size" */
    }

    Cell* result = make_cell_nil();
    int len = 1;

    for (int j = 0; j < n_groups; j++) {
        Cell* vr = make_cell_integer(groups[j]);
        Cell* vl;
        const struct group *gr = getgrgid(groups[j]);
        if (gr) {
            vl = make_cell_string(gr->gr_name);
        } else {
            vl = make_cell_string("");
        }
        result = make_cell_pair(make_cell_pair(vr, vl), result);
        result->len = len;
        len++;
    }
    return result;
}


/* (get-cwd)
 * Returns the current working directory of the process
 * as a string. */
static Cell* system_get_cwd( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-cwd");
    if (err) { return err; }

    char pwd[PATH_MAX + 1];
    errno = 0;

    if (getcwd(pwd, sizeof(pwd)) == NULL) {
        return make_cell_error(
            fmt_err("get-cwd: getcwd() call failed: %s", strerror(errno)),
            OS_ERR);
    }
    return make_cell_string(pwd);
}


/* (chdir string)
 * Changes the CWD of the process to the path
 * represented by string. */
static Cell* system_chdir( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 1, "chdir");
    if (err) { return err; }
    if (a->cell[0]->type != CELL_STRING) {
        return make_cell_error(
            "chdir: path argument must be a string",
            TYPE_ERR);
    }

    char* path = tilde_expand(a->cell[0]->str);
    if (chdir(path) == -1) {
        return make_cell_error(
            fmt_err("chdir: %s: %s", path, strerror(errno)),
            OS_ERR);
    }
    return True_Obj;
}


/* (uname)
 * Returns a 5-tuple (ie: a list of length five) which contains system and platform information
 * as per the system 'uname' command. */
static Cell* system_uname( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "uname");
    if (err) { return err; }

    struct utsname uts;
    if (uname(&uts) == -1) {
        return make_cell_error(
            fmt_err("uname: %s", strerror(errno)),
            OS_ERR);
    }
    Cell* result = make_cell_nil();
    result = make_cell_pair(make_cell_string(uts.machine), result);
    result->len = 1;
    result = make_cell_pair(make_cell_string(uts.version), result);
    result->len = 2;
    result = make_cell_pair(make_cell_string(uts.release), result);
    result->len = 3;
    result = make_cell_pair(make_cell_string(uts.nodename), result);
    result->len = 4;
    result = make_cell_pair(make_cell_string(uts.sysname), result);
    result->len = 5;

    return result;
}


/* (chmod path mode)
 * Changes the mode bits, specified by integer (represented in octal) arg 'mode',
 * of the file path represented by 'path', passed as a string. */
static Cell* system_chmod( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 2, "chmod");
    if (err) { return err; }
    if (a->cell[0]->type != CELL_STRING) {
        return make_cell_error(
            "chmod: path argument must be a string",
            TYPE_ERR);
    }
    if (a->cell[1]->type != CELL_INTEGER) {
        return make_cell_error(
            "chmod: mode argument must be an (octal) integer",
            TYPE_ERR);
    }
    /*TODO: Sanitize Mode Arg*/
    if (chmod(a->cell[0]->str, (mode_t)a->cell[1]->integer_v) != 0) {
        make_cell_error(
            fmt_err("chmod: %s", strerror(errno)),
            OS_ERR);
    }
    return True_Obj;
}


/* (uptime)
 * Returns information about the system's uptime and load average. The information is returned in a list of length 3.
 * The first item is an integer representing uptime in seconds. The second item is a human-readable uptime string of
 * the form "up 31 days 16:37". The third item is itself a three item list of floats which represent the 1, 5, and 15-
 * minute load average figures in that order. */
static Cell* system_uptime( [[ maybe_unused ]] const Lex* e, const Cell* a) {
    Cell* err = CHECK_ARITY_EXACT(a, 0, "uptime");
    if (err) { return err; }

    uint64_t days; uint32_t hours; uint32_t minutes;
    uint32_t uptime_in_days; uint32_t uptime_in_hours;
    uint64_t uptime_in_seconds;
    double av1; double av2; double av3;
#ifdef __linux__
    /* Get uptime Linux */
    struct sysinfo s_info;
    if (sysinfo(&s_info) == -1) {
        return make_cell_error(
            fmt_err("uptime: sysinfo read failed: %s", strerror(errno)),
            OS_ERR);
    }

    uptime_in_seconds = s_info.uptime;

    /* Get load average Linux */
    av1 = (double)s_info.loads[0] / LOADS_SCALE;
    av2 = (double)s_info.loads[1] / LOADS_SCALE;
    av3 = (double)s_info.loads[2] / LOADS_SCALE;
#else
    /* Get uptime OS X / *BSD */
    struct timeval boot_time;
    size_t len = sizeof(boot_time);
    int mib[2] = { CTL_KERN, KERN_BOOTTIME };

    if (sysctl(mib, 2, &boot_time, &len, NULL, 0) < 0 ) {
        return make_cell_error(
            "uptime: failed to get uptime from OS",
            OS_ERR);
    }

    const time_t boot_sec = boot_time.tv_sec;
    const time_t current_sec = time(nullptr);
    uptime_in_seconds = (long)difftime(current_sec, boot_sec);

    /* Get load average *BSD. */
#if defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
    double loadavg[3];
    if (getloadavg(loadavg, nitems(loadavg)) == -1) {
        return make_cell_error(
            "uptime: failed to get load average from OS",
            OS_ERR);
    }
    av1 = loadavg[0];
    av2 = loadavg[1];
    av3 = loadavg[2];

    /* Get load average OS X */
#else
    struct loadavg loads;
    size_t load_len = sizeof(loads);
    int mib2[2] = { CTL_VM, VM_LOADAVG };

    if (sysctl(mib2, 2, &loads, &load_len, NULL, 0) < 0) {
        return make_cell_error(
            "uptime: failed to get load average from OS",
            OS_ERR);
    }

    av1 = (float)loads.ldavg[0] / (float)loads.fscale;
    av2 = (float)loads.ldavg[1] / (float)loads.fscale;
    av3 = (float)loads.ldavg[2] / (float)loads.fscale;
#endif
#endif

    /* Factor seconds into larger units */
    days = uptime_in_seconds / ONE_DAY;
    uptime_in_days = uptime_in_seconds - (days * ONE_DAY);
    hours = uptime_in_days / ONE_HOUR;
    uptime_in_hours = uptime_in_days - (hours * ONE_HOUR);
    minutes = uptime_in_hours / ONE_MINUTE;

    /* Format human-readable string. */
    char s_buffer[UPTIME_BUF_SIZE];
    snprintf(s_buffer, sizeof(s_buffer), "up %" PRIu64 " day%s %02d:%02d",
        days, (days != 1) ? "s" : "", hours, minutes);
    Cell* up_s = make_cell_string(s_buffer);

    /* Raw seconds. */
    Cell* ip_i = make_cell_integer((long long)uptime_in_seconds);

    /* Load scale. */
    Cell* ls_1 = make_cell_real(av1);
    Cell* ls_2 = make_cell_real(av2);
    Cell* ls_3 = make_cell_real(av3);

    /* Organize results into list. */
    Cell* result = make_cell_nil();

    Cell* load_list = make_cell_nil();
    load_list = make_cell_pair(ls_3, load_list);
    load_list = make_cell_pair(ls_2, load_list);
    load_list = make_cell_pair(ls_1, load_list);

    result = make_cell_pair(load_list, result);
    result = make_cell_pair(up_s, result);
    result = make_cell_pair(ip_i, result);

    return result;
}


/* (system string)
 * Forks a new process and runs the command specified by string in a new shell.
 * Returns the exit status of the command as an integer. */
static Cell* system_system( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 1, "system");
    if (err) { return err; }
    err = check_arg_types(a, CELL_STRING, "system");
    if (err) { return err; }

    char* cmd = a->cell[0]->str;

    /* This is necessary to clear the REPL input bolding. */
    fprintf(stdout, "%s", ANSI_RESET);
    fflush(stdout);


    const pid_t pid = fork();
    int status;

    if (pid < 0) {
        status = -1;
    } else if (pid == 0) {
        /* child */
        execl("/bin/sh", "sh", "-c", cmd, (char *)nullptr);
        _exit(EXECL_ERROR);     /* execl error */
    } else {
        /* parent */
        while (waitpid(pid, &status, 0) < 0) {
            if (errno != EINTR) {
                status = -1; /* error other than EINTR from waitpid() */
                break;
            }
        }
    }
    return make_cell_integer(status);
}


/* (sleep n)
 * Causes the running process to sleep for n seconds. */
static Cell* system_sleep( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 1, "sleep");
    if (err) { return err; }
    err = check_arg_types(a, CELL_INTEGER, "sleep");
    if (err) { return err; }

    /* sleep does not error. It may return non-zero
     * if the sleep is interrupted by a signal. */
    sleep(a->cell[0]->integer_v);
    return USP_Obj;
}


/* (get-hostname)
 * Returns the hostname of the system as a string. */
static Cell* system_get_hostname( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "get-hostname");
    if (err) { return err; }

    const long host_name_max = sysconf(_SC_HOST_NAME_MAX);
    char hostname[host_name_max + 1];
    if (gethostname(hostname, host_name_max + 1) != 0) {
        return make_cell_error(
            fmt_err("get-hostname: %s", strerror(errno)),
            OS_ERR);
    }
    return make_cell_string(hostname);
}


/* (cpu-count)
 * Returns the number of processors as an integer. */
static Cell* system_get_nproc( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "cpu-count");
    if (err) { return err; }

    long n_cpu = sysconf(_SC_NPROCESSORS_CONF);
    if (n_cpu == -1) {
        return make_cell_error(
            fmt_err("cpu-count: %s", strerror(errno)),
            OS_ERR);
    }
    return make_cell_integer(n_cpu);
}


/* (is-root?)
 * Returns #true if the effective uid of the currently running process is 0,
 * otherwise, returns #false. */
static Cell* system_is_root( [[ maybe_unused ]] const Lex* e, const Cell* a)
{
    Cell* err = CHECK_ARITY_EXACT(a, 0, "is-root?");
    if (err) { return err; }

    const uid_t uid = getuid();
    if (uid == 0) {
        return True_Obj;
    }
    return False_Obj;
}


static const CznExport system_exports[] = {
    { "get-pid",        system_get_pid },
    { "get-ppid",       system_get_ppid },
    { "get-env-var",    system_get_env_var },
    { "get-env-vars",   system_get_env_vars },
    { "get-uid",        system_get_uid },
    { "get-gid",        system_get_gid },
    { "get-euid",       system_get_euid },
    { "get-egid",       system_get_egid },
    { "get-username",   system_get_username },
    { "get-groups",     system_get_groups },
    { "get-cwd",        system_get_cwd },
    { "chdir",          system_chdir },
    { "uname",          system_uname },
    { "chmod!",         system_chmod },
    { "uptime",         system_uptime },
    { "system",         system_system },
    { "sleep",          system_sleep },
    { "get-hostname",   system_get_hostname },
    { "get-home",       system_get_home },
    { "get-path",       system_get_path },
    { "cpu-count",      system_get_nproc },
    { "is-root?",       system_is_root },
    { "set-uid!",       system_set_uid },
    { "set-gid!",       system_set_gid },
};


static const CznExportTable system_table = {
    .exports = system_exports,
    .count   = sizeof(system_exports) / sizeof(system_exports[0]),
};


extern const CznExportTable* cozenage_library_init()
{
    return &system_table;
}

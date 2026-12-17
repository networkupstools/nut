/* upsmon - monitor power status over the 'net (talks to upsd via TCP)

   Copyright (C)
     1998  Russell Kroll <rkroll@exploits.org>
     2012  Arnaud Quette <arnaud.quette.free.fr>
     2017  Eaton (author: Arnaud Quette <ArnaudQuette@Eaton.com>)
     2020-2026  Jim Klimov <jimklimov+nut@gmail.com>

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
 */

#include "common.h"

#include <sys/stat.h>
#ifndef WIN32
# include <sys/wait.h>
# include <sys/socket.h>
# include <unistd.h>
# include <fcntl.h>
#else	/* WIN32 */
# include "wincompat.h"
#endif	/* WIN32 */

#include "nut_stdint.h"
#include "upsclient.h"
#include "upsmon.h"
#include "parseconf.h"
#include "timehead.h"

#ifdef HAVE_STDARG_H
# include <stdarg.h>
#endif
#ifdef HAVE_SYS_STDARG_H
# include <sys/stdarg.h>
#endif

/* name-swap in libupsclient consumer to simplify the look of code base */
#define builtin_setproctag(x)	setproctag(x)
#define setproctag(x)	do { builtin_setproctag(x); upscli_upslog_setproctag(x, nut_common_cookie()); } while(0)

/* Argument array for respective program, where [0] is the program name,
 * followed by (argc-1) possible command-line argument tokens, with a
 * NULL value in the end as the [argc]'th entry. Overall (argc+1) items
 * if at all populated, minimum 2 for the program name and NULL sentinel.
 * Concatenated value of NOTIFYCMD is also stored to ease debug logging,
 * but is not used directly for program calls (value of SHUTDOWNCMD is
 * currently passed to system() as concatenated, not as an array). */
static	char	**shutdowncmd_argv = NULL, **notifycmd_argv = NULL, *shutdowncmd_concat = NULL, *notifycmd_concat = NULL;
static	size_t	shutdowncmd_argc = 0, notifycmd_argc = 0;
static	char	*powerdownflag = NULL, *configfile = NULL;

static	unsigned int	minsupplies = 1, sleepval = 5;

	/* sum of all power values from config file */
static	unsigned int	totalpv = 0;

	/* default TTL of a device gone AWOL, 3 x polling interval = 15 sec */
static	int deadtime = 15;

	/* default polling interval = 5 sec */
static	unsigned int	pollfreq = 5, pollfreqalert = 5;

	/* If pollfail_log_throttle_max > 0, error messages for same
	 * state of an UPS (e.g. "Data stale" or "Driver not connected")
	 * will only be repeated every so many POLLFREQ loops.
	 * If pollfail_log_throttle_max == 0, such error messages will
	 * only be reported once when that situation starts, and ends.
	 * By default (or for negative values) it is logged every pollfreq
	 * loop cycle (which can abuse syslog and its storage), same as
	 * if "max = 1".
	 * To support this, each utype_t (UPS) structure tracks individual
	 * pollfail_log_throttle_count and pollfail_log_throttle_state
	 */
static	int	pollfail_log_throttle_max = -1;

	/* We support "administrative OFF" for power devices which can
	 * be managed to turn off their load while the UPS or ePDU remains
	 * accessible for monitoring and management. This toggle allows
	 * to delay propagation of such state into a known loss of a feed
	 * (possibly triggering FSD on MONITOR'ing clients that are in fact
	 * still alive - e.g. with multiple power sources), because when
	 * some devices begin battery calibration, they report "OFF" for
	 * a few seconds and only then they report "CAL" after switching
	 * all the power relays (causing false-positives for FSD trigger).
	 * A negative value means to disable decreasing the power-source
	 * counter in such cases, and a zero makes the effect immediate.
	 * NOTE: so far we support the device reporting an "OFF" state
	 * which usually means completely un-powering the load; TODO was
	 * logged for adding similar support for just some outlets/groups.
	 */
static	int	offdurationtime = 30;

	/* Normally we raise alarms for immediate shutdown for consumers
	 * of an UPS known to be on battery (OB) and achieving the low
	 * battery status (LB), if that is their last remaining power
	 * source to satisfy their MINSUPPLIES setting.
	 * In some cases, users may want to delay raising the alarm
	 * (using the OBLBDURATION option) at their discretion and risk
	 * of an ungraceful shutdown.
	 * UPS state polling frequency will be the minimum of this delay
	 * and POLLFREQALERT (as normally applied for "OB" devices) when
	 * this situation is in place.
	 * Non-positive values are currently treated as 0 (immediate FSD).
	 */
static	int	oblbdurationtime = 0;

	/* secondary hosts are given 15 sec by default to logout from upsd */
static	int	hostsync = 15;

	/* default replace battery warning interval (seconds) */
static	int	rbwarntime = 43200;

	/* default "all communications down" warning interval (seconds) */
static	int	nocommwarntime = 300;

	/* default interval between the shutdown warning and the shutdown */
static	unsigned int	finaldelay = 5;

	/* set by SIGHUP handler, cleared after reload finishes */
static	int	reload_flag = 0;

	/* set after SIGINT, SIGQUIT, or SIGTERM */
static	int	exit_flag = 0;

	/* set if ALARM status can cause UPS to become critical (e.g. when no-comms) */
static	int	alarmcritical = 1;

	/* Set the time (in seconds) after which OVER can result in a UPS to be
	considered critical (e.g. when not communicating). Negative values will
	prevent a UPS from ever becoming critical from overload. A value of zero
	will have the UPS instantly be considered critical in such situations. */
static	int	overdurationtime = -1;

	/* userid for unprivileged process when using fork mode */
static	char	*run_as_user = NULL;

	/* SSL details - where to find certs, whether to use them */
static	char	*authconf_configured = NULL;	/* location of a nutauth.conf file, if requested via upsmon.conf */
static	upscli_authconf_t	*ac_default = NULL;

	/* Legacy SSL details (before AUTHCONF was introduced),
	 * now those keywords populate "global defaults" entry
	 * in the AUTHCONF list, and are not used directly. */
/*static	char	*certpath = NULL;	// NSS database or OpenSSL CA collection, a directory */
/*static	char	*certname = NULL;	// Client cert subject name (optionally validate that we got the right one) */
/*static	char	*certpasswd = NULL;	// Private key password */
/*static	char	*certfile = NULL;	// OpenSSL client cert, a PEM file */
/*static	int	certverify = 0;		// don't verify by default */
/*static	int	forcessl = 0;		// don't require ssl by default */

static	int	shutdownexitdelay = 0;	/* by default doshutdown() exits immediately */
static	int	userfsd = 0, pipefd[2];
	/* Should we run "all in one" (e.g. as root) or split
	 * into two upsmon processes for some more security? */
#ifndef WIN32
static	int	use_pipe = 1;
static	pid_t	pid_pipechild = -1;
#else	/* WIN32 */
	/* Do not fork in WIN32 */
static	int	use_pipe = 0;
static	HANDLE	mutex = INVALID_HANDLE_VALUE;
#endif	/* WIN32 */

static	utype_t	*firstups = NULL;

static	int	opt_af = AF_UNSPEC;

#ifndef WIN32
	/* signal handling things */
static	struct sigaction sa;
static	sigset_t nut_upsmon_sigmask;
#endif	/* !WIN32 */

#ifdef HAVE_SYSTEMD
# define SERVICE_UNIT_NAME "nut-monitor.service"
#endif	/* HAVE_SYSTEMD */

/* If we successfully use Inhibit() to be notified about
 * the OS going to sleep, this is the messenger variable:
 */
static	TYPE_FD	sleep_inhibitor_fd = ERROR_FD;
static	int	sleep_inhibitor_status = -2;

/* Track whether a wake-up was expected (announced suspend) or
 * was inferred from an unexpected time jump. This helps avoid
 * reporting SUSPEND_FINISHED for unannounced clock adjustments
 * (e.g. RTC invalid at boot and NTP correction).
 */
static	int	wake_expected = 0;              /* set when NOTIFY_SUSPEND_STARTING was sent */
static	int	unexpected_timejump = 0;        /* set when we infer a time jump without prior suspend */
static	char	unexpected_timejump_msg[SMALLBUF];  /* optional detail text about time jump */

/* Users can pass a -D[...] option to enable debugging.
 * For the service tracing purposes, also the upsmon.conf
 * can define a debug_min value in the global section,
 * to set the minimal debug level (CLI provided value less
 * than that would not have effect, can only have more).
 */
static	int	nut_debug_level_global = -1;
/* Debug level specified via command line - we revert to
 * it when reloading if there was no DEBUG_MIN in ups.conf
 */
static	int	nut_debug_level_args = 0;

/* pre-declare internal methods */
static int get_var(utype_t *ups, const char *var, char *buf, size_t bufsize);
static void set_alarm(void);
static void clear_alarm(void);

static void setflag(int *val, int flag)
{
	*val |= flag;
}

static void clearflag(int *val, int flag)
{
	*val ^= (*val & flag);
}

static int flag_isset(int num, int flag)
{
	return ((num & flag) == flag);
}

static int try_restore_pollfreq(utype_t *ups) {
	/* Use relaxed pollfreq if we are not in a hardware
	 * power state that is prone to UPS disappearance.
	 * Note: ECO mode not considered easily fatal here!
	 */
	if (!flag_isset(ups->status, ST_ONBATT | ST_OFF | ST_BYPASS | ST_ALARM |
		ST_CAL | ST_OVER | ST_TRIM | ST_BOOST
	)) {
		sleepval = pollfreq;
		return 1;
	}
	return 0;
}

static void wall(const char *text)
{
#ifndef WIN32
	FILE	*wf;

	wf = popen("wall", "w");

	if (!wf) {
		upslog_with_errno(LOG_NOTICE, "Can't invoke wall");
		return;
	}

	fprintf(wf, "%s\n", text);
	pclose(wf);
#else	/* WIN32 */
#	define MESSAGE_CMD "message.exe"
	char	*argv[3];
	int	ret;

	argv[0] = MESSAGE_CMD;
	argv[1] = (char *)text;
	argv[2] = NULL;

	upsdebugx(6, "%s: executing %s with message: %s", __func__, MESSAGE_CMD, NUT_STRARG(text));
	ret = _spawnvp(_P_WAIT, MESSAGE_CMD, (const char * const *)argv);
	if (ret != 0) {
		upslog_with_errno(LOG_NOTICE, "Can't invoke wall (status: %d)", ret);
	}
#endif	/* WIN32 */
}

#ifdef WIN32
typedef struct async_notify_s {
	char *notice;
	int flags;
	char *ntype;
	char *upsname;
	char *date;
} async_notify_t;

static unsigned __stdcall async_notify(LPVOID param)
{
	int	ret;

	/* the following code is a copy of the content of the NOT WIN32 part of
	 * "notify" function below */

	async_notify_t *data = (async_notify_t *)param;

	if (flag_isset(data->flags, NOTIFY_WALL)) {
		char	notice[LARGEBUF];

		snprintf(notice, sizeof(notice), "%s: %s", data->date, data->notice);
		wall(notice);
	}

	if (flag_isset(data->flags, NOTIFY_EXEC)) {
		if (notifycmd_argc > 0) {
			/* We will add one argument, plus one NULL sentinel, after argc original entries */
			char	**argv = (char**)xcalloc(notifycmd_argc + 2, sizeof(char *));

			/* For logging note that notifycmd_concat is quoted as appropriate */
			upsdebugx(6, "%s: Calling NOTIFYCMD as %s with notice: %s",
				__func__, NUT_STRARG(notifycmd_concat), NUT_STRARG(data->notice));
			if (data->upsname)
				setenv("UPSNAME", data->upsname, 1);
			else
				setenv("UPSNAME", "", 1);

			setenv("NOTIFYTYPE", data->ntype, 1);
			/* Copy entries [0]..[argc-1] */
			memcpy(argv, notifycmd_argv, notifycmd_argc * sizeof(char *));
			argv[notifycmd_argc] = (char*)(data->notice);
			argv[notifycmd_argc + 1] = NULL;
			ret = _spawnvp(_P_WAIT, notifycmd_argv[0], (const char * const *)argv);
			if (ret == -1) {
				upslog_with_errno(LOG_ERR, "%s: _spawnvp failed", __func__);
			}
			free(argv);
		}
	}

	free(data->notice);
	free(data->ntype);
	free(data->upsname);
	free(data->date);
	free(data);
	return 1;
}
#endif	/* WIN32 */

static void notify(const char *notice, unsigned int flags, const char *ntype,
			const char *upsname)
{
#ifndef WIN32
	int	ret;
#endif	/* !WIN32 */

	upsdebugx(6, "%s: sending notification for [%s]: type %s with flags 0x%04x: %s",
		__func__, upsname ? upsname : "upsmon itself", ntype, flags, NUT_STRARG(notice));

	if (flag_isset(flags, NOTIFY_IGNORE)) {
		upsdebugx(6, "%s: NOTIFY_IGNORE", __func__);
		return;
	}

	if (flag_isset(flags, NOTIFY_SYSLOG)) {
		upsdebugx(6, "%s: NOTIFY_SYSLOG (as LOG_NOTICE)", __func__);
		upslogx(LOG_NOTICE, "%s", NUT_STRARG(notice));
	}

#ifndef WIN32
	/* fork here so upsmon doesn't get wedged if the notifier is slow */
	ret = fork();

	if (ret < 0) {
		upslog_with_errno(LOG_ERR, "Can't fork to notify");
		return;
	}

	if (ret != 0) {	/* parent */
		upsdebugx(2, "%s (parent): forked a child to notify via subprocesses", __func__);
		return;
	}

	/* child continues and does all the work */
	setproctag("notify");
	upsdebugx(2, "%s (%schild): forked to notify via subprocesses",
		__func__, use_pipe ? "grand" : "");

	if (flag_isset(flags, NOTIFY_WALL)) {
		upsdebugx(6, "%s (%schild): NOTIFY_WALL",
			__func__, use_pipe ? "grand" : "");
		wall(notice);
	}

	if (flag_isset(flags, NOTIFY_EXEC)) {
		if (notifycmd_argc > 0) {
			/* We will add one argument, plus one NULL sentinel, after argc original entries */
			char	**argv = (char**)xcalloc(notifycmd_argc + 2, sizeof(char *));

			/* For logging note that notifycmd_concat is quoted as appropriate */
			upsdebugx(6, "%s (%schild): NOTIFY_EXEC: calling NOTIFYCMD as %s with notice: '%s'",
				__func__, use_pipe ? "grand" : "",
				NUT_STRARG(notifycmd_concat), NUT_STRARG(notice));

			if (upsname)
				setenv("UPSNAME", upsname, 1);
			else
				setenv("UPSNAME", "", 1);

			setenv("NOTIFYTYPE", ntype, 1);
			/* Copy entries [0]..[argc-1] */
			memcpy(argv, notifycmd_argv, notifycmd_argc * sizeof(char *));
			argv[notifycmd_argc] = (char*)notice;
			argv[notifycmd_argc + 1] = NULL;
			execvp(notifycmd_argv[0], argv);
			/* execvp() only returns on error */
			upslog_with_errno(LOG_ERR, "%s: execvp(%s) failed",
				__func__, NUT_STRARG(notifycmd_concat));
			free(argv);
			exit(EXIT_FAILURE);
		} else {
			upsdebugx(6, "%s (%schild): NOTIFY_EXEC: no NOTIFYCMD was configured",
				__func__, use_pipe ? "grand" : "");
		}
	}

	upsdebugx(6, "%s (%schild): exiting after notifications",
		__func__, use_pipe ? "grand" : "");

	exit(EXIT_SUCCESS);
#else	/* WIN32 */
	async_notify_t * data;
	time_t t;

	data = malloc(sizeof(async_notify_t));
	data->notice = strdup(notice);
	data->flags = flags;
	data->ntype = strdup(ntype);
	data->upsname = strdup(upsname);
	t = time(NULL);
	data->date = strdup(ctime(&t));

	_beginthreadex(
			NULL,	/* security FIXME */
			0,	/* stack size */
			async_notify,
			(void *)data,
			0,	/* Creation flags */
			NULL	/* thread id */
		      );
#endif	/* WIN32 */
}

static void do_notify(const utype_t *ups, unsigned int ntype, const char *extra)
{
	int	i;
	char	msg[SMALLBUF], *upsname = NULL;

	/* grab this for later */
	if (ups)
		upsname = ups->sys;

	for (i = 0; notifylist[i].name != NULL; i++) {
		if (notifylist[i].type == ntype) {
			const char	*msgfmt = (notifylist[i].msg ? notifylist[i].msg : notifylist[i].stockmsg);
			const char	*s = strstr(msgfmt, "%s");

			upsdebugx(2, "%s: ntype 0x%04x (%s)",
				__func__, ntype,
				notifylist[i].name);

#include "nut-pragmas-format-nonliteral.h"
			if (s) {
				/* FIXME: Check user inputs to rule out
				 *  any *OTHER* formatting characters.
				 *  NOTE: Not addressing now, PR pending
				 *  and queued for NUT v2.8.4 */

				/* Got at least one "%s" */
				if (strstr(s + 1, "%s")) {
					/* Got a second "%s" */
					/* FIXME: if (extra != NULL) and we
					 *  only have one "%s", plaster another
					 *  to "msgfmt" and follow this path?
					 */
					snprintf_dynamic(msg, sizeof(msg),
						msgfmt,
						"%s%s",
						upsname ? upsname : "",
						NUT_STRARG(extra));
				} else {
					/* Only one %s, may be NOTIFY_SUSPEND_TIMEJUMP_UNEXPECTED
					 * or simliar message not specific to a device */
					snprintf_dynamic(msg, sizeof(msg),
						msgfmt,
						"%s",
						ups ? (upsname ? upsname : "" ) : NUT_STRARG(extra));
				}
			} else {
				/* No "%s" in this msgfmt! e.g. NOTIFY_NOPARENT,
				 * SUSPEND_STARTING, SUSPEND_FINISHED ... */
				snprintf(msg, sizeof(msg), "%s", msgfmt);
			}
#include "nut-pragmas-format-nonliteral-end.h"
			notify(msg, notifylist[i].flags, notifylist[i].name,
				upsname);

			upsdebugx(3, "%s: ntype 0x%04x (%s) finished",
				__func__, ntype, notifylist[i].name);

			return;
		}
	}

	/* not found ?! */
}

/* check if we need "primary" mode (managerial permissions)
 * on the server for this ups, and apply for them then.
 * Returns 0 in case of error, 1 otherwise (including when
 * we do not need to try becoming a primary). This currently
 * propagates further as the return value of do_upsd_auth().
 */
/* TODO: Includes API change in NUT 2.8.0 to replace deprecated
 * keywords "MASTER" with "PRIMARY", and "SLAVE" with "SECONDARY",
 * (and backwards-compatible alias handling)
 */
static int apply_for_primary(utype_t *ups)
{
	char	buf[SMALLBUF];
	char	upscli_readraw_error;

	/* don't bother if we're not configured as a primary for this ups */
	if (!flag_isset(ups->status, ST_PRIMARY))
		return 1;

	/* this shouldn't happen (LOGIN checks it earlier) */
	if ((ups->upsname == NULL) || (strlen(ups->upsname) == 0)) {
		upslogx(LOG_ERR, "Set primary managerial mode on UPS [%s] failed: empty upsname",
			ups->sys);
		return 0;
	}

	/* Use PRIMARY first but if talking to older server, retry with MASTER */
	snprintf(buf, sizeof(buf), "PRIMARY %s\n", ups->upsname);

	if (upscli_sendline(&ups->conn, buf, strlen(buf)) < 0) {
		/* File descriptor not suitable, net_write() errors, etc.
		 * Not connected to issues with PRIMARY vs. MASTER keyword.
		 */
		upslogx(LOG_ALERT, "Can't set primary managerial mode on UPS [%s] - %s",
			ups->sys, upscli_strerror(&ups->conn));
		return 0;
	}

	if (upscli_readline(&ups->conn, buf, sizeof(buf)) == 0) {
		if (!strncmp(buf, "OK", 2))
			return 1;

		/* Try the older keyword */
		upsdebugx(3,
			"%s: Server did not grant PRIMARY mode on UPS [%s], "
			"retry with older MASTER keyword",
			__func__, ups->upsname);
		snprintf(buf, sizeof(buf), "MASTER %s\n", ups->upsname);

		if (upscli_sendline(&ups->conn, buf, strlen(buf)) < 0) {
			upslogx(LOG_ALERT, "Can't set primary managerial mode on UPS [%s] - %s",
				ups->sys, upscli_strerror(&ups->conn));
			return 0;
		}

		if (upscli_readline(&ups->conn, buf, sizeof(buf)) == 0) {
			if (!strncmp(buf, "OK", 2))
				return 1;

			upscli_readraw_error = 0;
		}
		else {
			upscli_readraw_error = 1;
		}
	}
	else {
		upscli_readraw_error = 1;
	}

	if (upscli_readraw_error == 0) {
		/* not ERR, but not caught by readline either? */
		upslogx(LOG_ALERT, "Primary managerial privileges unavailable on UPS [%s]",
			ups->sys);
		upslogx(LOG_ALERT, "Response: [%s]", buf);
	}
	else {	/* something caught by readraw's parsing call */
		upslogx(LOG_ALERT, "Primary managerial privileges unavailable on UPS [%s]",
			ups->sys);
		upslogx(LOG_ALERT, "Reason: %s", upscli_strerror(&ups->conn));
	}

	return 0;
}

/* authenticate to upsd, plus do LOGIN and apply for PRIMARY/MASTER privileges
 * if applicable to this ups device MONITORing configuration */
static int do_upsd_auth(utype_t *ups)
{
	char	buf[SMALLBUF];

	if (upscli_authenticate(&ups->conn, ups->un, ups->pw, 0, 0) < 0) {
		upslogx(LOG_ERR, "Authentication on [%s] failed: %s",
			ups->sys, upscli_strerror(&ups->conn));
		return 0;
	}

	/* we require a upsname now */
	if ((ups->upsname == NULL) || (strlen(ups->upsname) == 0)) {
		upslogx(LOG_ERR, "Login to UPS [%s] failed: empty upsname",
			ups->sys);
		return 0;
	}

	/* password is set, let's login */
	snprintf(buf, sizeof(buf), "LOGIN %s\n", ups->upsname);

	if (upscli_sendline(&ups->conn, buf, strlen(buf)) < 0) {
		upslogx(LOG_ERR, "Login to UPS [%s] failed: %s",
			ups->sys, upscli_strerror(&ups->conn));
		return 0;
	}

	if (upscli_readline(&ups->conn, buf, sizeof(buf)) < 0) {
		upslogx(LOG_ERR, "Can't login to UPS [%s]: %s",
			ups->sys, upscli_strerror(&ups->conn));
		return 0;
	}

	/* catch insanity from the server - not ERR and not OK either */
	if (strncmp(buf, "OK", 2) != 0) {
		upslogx(LOG_ERR, "Login on UPS [%s] failed - got [%s]",
			ups->sys, buf);
		return 0;
	}

	/* finally - everything is OK */
	upsdebugx(1, "Logged into UPS %s", ups->sys);
	setflag(&ups->status, ST_LOGIN);

	/* now see if we also need to test primary managerial-mode permissions */
	return apply_for_primary(ups);
}

/* set flags and make announcements when a UPS has been checked successfully */
static void ups_is_alive(utype_t *ups)
{
	time_t	now;

	time(&now);
	ups->lastpoll = now;

	if (ups->commstate == 1)		/* already known */
		return;

	/* only notify for 0->1 transitions (to ignore the first connect) */
	if (ups->commstate == 0)
		do_notify(ups, NOTIFY_COMMOK, NULL);

	ups->commstate = 1;
}

/* handle all the notifications for a missing UPS in one place */
static void ups_is_gone(utype_t *ups)
{
	time_t	now;

	/* first time: clear the flag and throw the first notifier */
	if (ups->commstate != 0) {
		ups->commstate = 0;

		/* COMMBAD is the initial loss of communications */
		do_notify(ups, NOTIFY_COMMBAD, NULL);
		return;
	}

	time(&now);

	/* first only act if we're <nocommtime> seconds past the last poll */
	if ((now - ups->lastpoll) < nocommwarntime)
		return;

	/* now only complain if we haven't lately */
	if ((now - ups->lastncwarn) > nocommwarntime) {
		/* NOCOMM indicates a persistent condition */
		do_notify(ups, NOTIFY_NOCOMM, NULL);
		ups->lastncwarn = now;
	}
}

static void ups_is_off(utype_t *ups)
{
	time_t	now;

	time(&now);

	if (flag_isset(ups->status, ST_OFF)) {	/* no change */
		upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
		if (ups->offsince < 1) {
			/* Should not happen, but just in case */
			ups->offsince = now;
		} else {
			if (offdurationtime > 0 && (now - ups->offsince) > offdurationtime) {
				/* This should be a rare but urgent situation
				 * that warrants an extra notification? */
				upslogx(LOG_WARNING, "%s: %s is in state OFF for %d sec, "
					"assuming the line is not fed "
					"(if it is calibrating etc., check "
					"the upsmon 'OFFDURATION' option)",
					__func__, ups->sys, (int)(now - ups->offsince));
				ups->offstate = 1;
			}
		}
		return;
	}

	sleepval = pollfreqalert;	/* bump up polling frequency */

	ups->offsince = now;
	if (offdurationtime == 0) {
		/* This should be a rare but urgent situation
		 * that warrants an extra notification? */
		upslogx(LOG_WARNING, "%s: %s is in state OFF, assuming the line is not fed (if it is calibrating etc., check the upsmon 'OFFDURATION' option)", __func__, ups->sys);
		ups->offstate = 1;
	} else
	if (offdurationtime < 0) {
		upsdebugx(1, "%s: %s is in state OFF, but we are not assuming the line is not fed (due to upsmon 'OFFDURATION' option)", __func__, ups->sys);
	}

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* must have changed from !OFF to OFF, so notify */
	do_notify(ups, NOTIFY_OFF, NULL);
	setflag(&ups->status, ST_OFF);
}

static void ups_is_notoff(utype_t *ups)
{
	/* Called when OFF is NOT among known states */
	ups->offsince = 0;
	ups->offstate = 0;
	if (flag_isset(ups->status, ST_OFF)) {	/* actual change */
		do_notify(ups, NOTIFY_NOTOFF, NULL);
		clearflag(&ups->status, ST_OFF);
		try_restore_pollfreq(ups);
	}
}

static void ups_is_bypass(utype_t *ups)
{
	if (flag_isset(ups->status, ST_BYPASS)) { 	/* no change */
		upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
		return;
	}

	sleepval = pollfreqalert;	/* bump up polling frequency */

	ups->bypassstate = 1;	/* if we lose comms, consider it AWOL */

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* must have changed from !BYPASS to BYPASS, so notify */

	do_notify(ups, NOTIFY_BYPASS, NULL);
	setflag(&ups->status, ST_BYPASS);
}

static void ups_is_notbypass(utype_t *ups)
{
	/* Called when BYPASS is NOT among known states */
	ups->bypassstate = 0;
	if (flag_isset(ups->status, ST_BYPASS)) {	/* actual change */
		do_notify(ups, NOTIFY_NOTBYPASS, NULL);
		clearflag(&ups->status, ST_BYPASS);
		try_restore_pollfreq(ups);
	}
}

static void ups_is_eco(utype_t *ups)
{
	if (flag_isset(ups->status, ST_ECO)) {	/* no change */
		upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
		return;
	}

	/* For example, Eaton defines ECO (High Efficiency) mode
	 * as a sort of hardware-monitored bypass with switch-over
	 * under 10ms into Online mode in case of troubles, instead
	 * of always running in dual-conversion mode (wasteful, safe).
	 * No reason to monitor it closely on NUT side.
	 */
	/*sleepval = pollfreqalert;*/	/* bump up polling frequency */

	ups->ecostate = 1;	/* if we lose comms, consider it AWOL */

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* must have changed from !ECO to ECO, so notify */

	/* FIXME: Dig in driver/vendor specific info points to discern
	 *  ECO, HE, ESS, ABM and other fancy words, with optional extra
	 *  string argument?
	 */
	do_notify(ups, NOTIFY_ECO, NULL);
	setflag(&ups->status, ST_ECO);
}

static void ups_is_noteco(utype_t *ups)
{
	/* Called when ECO is NOT among known states */
	ups->ecostate = 0;
	if (flag_isset(ups->status, ST_ECO)) {	/* actual change */
		do_notify(ups, NOTIFY_NOTECO, NULL);
		clearflag(&ups->status, ST_ECO);
		try_restore_pollfreq(ups);
	}
}

static void ups_is_alarm(utype_t *ups)
{
	/* Track the earlier reported string, re-notify if needed */
	static char	alarms_prev[SMALLBUF];
	char	alarms[SMALLBUF];

	if (flag_isset(ups->status, ST_ALARM)) { 	/* potentially no change */
		/* TODO: add device.alarm.count? */
		if (get_var(ups, "alarm", alarms, sizeof(alarms)) == 0) {
			if (!strcmp(alarms_prev, alarms)) {
				upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
			} else {
				upsdebugx(4, "%s: %s: updated ups.alarm value is %s",
					__func__, ups->sys, alarms);
				strncpy(alarms_prev, alarms, sizeof(alarms_prev));
				/* FIXME: Check for two "%s" placeholders? */
				do_notify(ups, NOTIFY_ALARM, alarms);
			}
		} else {
			upsdebugx(4, "%s: %s: still on alarm, failed to get current ups.alarm value, "
				"perhaps it is just a legacy driver (but we keep probing it to be safe)",
				__func__, ups->sys);
		}
		return;
	}

	sleepval = pollfreqalert;	/* bump up polling frequency */

	ups->alarmstate = 1;	/* if we lose comms, consider it AWOL */

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* must have changed from !ALARM to ALARM, so notify */

	/* Pass `ups.status` string as the extra argument,
	 * so if the formatting string allows - it is detailed
	 * in the notification. */
	if (get_var(ups, "alarm", alarms, sizeof(alarms)) == 0) {
		upsdebugx(4, "%s: %s: current ups.alarm value is %s",
			__func__, ups->sys, alarms);
		do_notify(ups, NOTIFY_ALARM, alarms);
	} else {
		upsdebugx(4, "%s: %s: failed to get current ups.alarm value, perhaps "
			"it is just a legacy driver (but we keep probing it to be safe)",
			__func__, ups->sys);
		do_notify(ups, NOTIFY_ALARM, "n/a");
		alarms[0] = '\0';
	}
	strncpy(alarms_prev, alarms, sizeof(alarms_prev));
	setflag(&ups->status, ST_ALARM);
}

static void ups_is_notalarm(utype_t *ups)
{
	/* Called when ALARM is NOT among known states */
	ups->alarmstate = 0;
	if (flag_isset(ups->status, ST_ALARM)) {	/* actual change */
		do_notify(ups, NOTIFY_NOTALARM, NULL);
		clearflag(&ups->status, ST_ALARM);
		try_restore_pollfreq(ups);
	}
}

static void ups_on_batt(utype_t *ups)
{
	if (flag_isset(ups->status, ST_ONBATT)) { 	/* no change */
		upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
		return;
	}

	sleepval = pollfreqalert;	/* bump up polling frequency */

	ups->linestate = 0;

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* must have changed from OL to OB, so notify */

	do_notify(ups, NOTIFY_ONBATT, NULL);
	setflag(&ups->status, ST_ONBATT);
	clearflag(&ups->status, ST_ONLINE);
}

static void ups_on_line(utype_t *ups)
{
	try_restore_pollfreq(ups);

	if (flag_isset(ups->status, ST_ONLINE)) {	/* no change */
		upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
		return;
	}

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* ignore the first OL at startup, otherwise send the notifier */
	if (ups->linestate != -1)
		do_notify(ups, NOTIFY_ONLINE, NULL);

	ups->linestate = 1;

	setflag(&ups->status, ST_ONLINE);
	clearflag(&ups->status, ST_ONBATT);
}

/* create the flag file if necessary (and if POWERDOWNFLAG is configured in
 * upsmon.conf); this can happen on both NUT servers and pure client machines
 */
static void set_pdflag(void)
{
	FILE	*pdf;

	/* NOTE: This method typically runs as root in the privileged
	 * sub-process, or if we do not use_pipe and run as a monolith.
	 */
	if (!powerdownflag) {
		upsdebugx(1, "%s: SKIP creation of a POWERDOWNFLAG file: not configured", __func__);
		return;
	}

	upsdebugx(1, "%s: populate POWERDOWNFLAG file: %s", __func__, powerdownflag);
	pdf = fopen(powerdownflag, "w");
	if (!pdf) {
		upslogx(LOG_ERR, "Failed to create power down flag!");
		return;
	}

	fprintf(pdf, "%s", SDMAGIC);
	fclose(pdf);
}

/* the actual shutdown procedure */
static void doshutdown(void)
	__attribute__((noreturn));

static void doshutdown(void)
{
	time_t	start;

	/* NOTE: This method typically runs in the unprivileged child
	 * sub-process, unless we do not use_pipe and run as a monolith.
	 * It can block for a while or forever (depending on SHUTOWNEXIT
	 * setting), otherwise it exits the (child part of) upsmon daemon.
	 */
	upsdebugx(1, "%s: starting...", __func__);

	upsnotify(NOTIFY_STATE_STOPPING, "Executing automatic power-fail shutdown");
	upsnotify_extend_timeout_usec = UPSNOTIFY_EXTEND_TIMEOUT_USEC_INFINITY;
	upsnotify(NOTIFY_STATE_EXTEND_TIMEOUT, NULL);

	/* this should probably go away at some point */
	upslogx(LOG_CRIT, "Executing automatic power-fail shutdown");
	wall("Executing automatic power-fail shutdown\n");

	do_notify(NULL, NOTIFY_SHUTDOWN, NULL);

	if (finaldelay > 0) {
		time_t	now;

		upsdebugx(1, "%s: waiting for FINALDELAY=%u (to let notification handling complete)...",
			__func__, finaldelay);

		/* FIXME: Track and check if the current system (or NUT build)
		 *  supports notifications and service watchdog in particular;
		 *  if not - use a chaper simple sleep(finaldelay) right away.
		 */
		time(&start);
		time(&now);

		while (difftime(now, start) < finaldelay) {
			sleep(1);
			upsnotify(NOTIFY_STATE_WATCHDOG, NULL);
			time(&now);
		}
	} else {
		upsdebugx(1, "%s: FINALDELAY=%u (not waiting to let notification handling complete)...",
			__func__, finaldelay);
	}

	/* If we would handle SHUTDOWNEXIT as a finite delay below,
	 * that time should include the duration of SHUTDOWNCMD too */
	time(&start);

	/* in the pipe model, we let the parent do this for us */
	if (use_pipe) {
		char	ch;
		ssize_t	wret;

		ch = 1;
		upslogx(2, "%s: call parent pipe for shutdown (async)", __func__);
		wret = write(pipefd[1], &ch, 1);

		if (wret < 1)
			upslogx(LOG_ERR, "Unable to call parent pipe for shutdown");
	} else {
		/* one process model = we do all the work here */
		int	sret;

#ifndef WIN32
		if (geteuid() != 0)
			upslogx(LOG_WARNING, "Not root, shutdown may fail");
#endif	/* !WIN32 */

		set_pdflag();

		upsdebugx(2, "%s: directly call shutdown command (sync)", __func__);
		upsnotify(NOTIFY_STATE_EXTEND_TIMEOUT, "Mono-process: calling shutdown command (directly)");

#ifdef WIN32
		SC_HANDLE SCManager;
		SC_HANDLE Service;
		SERVICE_STATUS Status;

		SCManager = OpenSCManager(
				NULL,	/* local computer */
				NULL,	/* ServiceActive database */
				SC_MANAGER_ALL_ACCESS); /* full access rights */

		if (NULL == SCManager) {
			upslogx(LOG_ERR, "OpenSCManager failed (%d)\n", (int)GetLastError());
		}
		else {
			Service = OpenService(SCManager,SVCNAME,SERVICE_STOP);
			if (Service == NULL) {
				upslogx(LOG_ERR,"OpenService  failed (%d)\n", (int)GetLastError());
			}
			else {
				ControlService(Service,SERVICE_CONTROL_STOP,&Status);
				/* Give time to the service to stop */
				Sleep(2000);
			}
		}
#endif	/* WIN32 */

		/* NOTE: Unlike NOTIFYCMD whose arg[0] MUST be a program path name
		 *  (so we can pass additional args safely), we do not currently
		 *  require that of the SHUTDOWNCMD whose one string may contain
		 *  further arguments right away. We, however, do support multi-token
		 *  syntax for that directive too.
		 */
		upsdebugx(1, "%s: upsmon mono-process: Calling shutdown command: %s",
			__func__, NUT_STRARG(shutdowncmd_concat));
		sret = system(shutdowncmd_concat);

		if (sret != 0)
			upslogx(LOG_ERR, "Unable to call shutdown command: %s",
				shutdowncmd_concat);
	}

	/* code below runs in the child (or only) process */
	upsdebugx(1, "%s: current exit_flag=%i", __func__, exit_flag);
	if (shutdownexitdelay == 0) {
		upsdebugx(1,
			"Exiting upsmon immediately "
			"after initiating shutdown, by default");
	} else {
		time_t	now;

		if (shutdownexitdelay < 0) {
			upslogx(LOG_WARNING,
				"Configured to not exit upsmon "
				"after initiating shutdown");
			upsnotify(NOTIFY_STATE_EXTEND_TIMEOUT, "Child/Mono-process: "
				"Configured to not exit upsmon after initiating shutdown");
		} else {
			upslogx(LOG_WARNING,
				"Configured to only exit upsmon SHUTDOWNEXIT=%d sec "
				"after initiating shutdown", shutdownexitdelay);
			upsnotify(NOTIFY_STATE_EXTEND_TIMEOUT, "Child/Mono-process: "
				"Configured to only exit upsmon some time after initiating shutdown");
		}
		if (exit_flag) {
			/* TOTHINK: Are there cases when we want to
			 * ignore it? Or is a SIGTERM, SIGBRK etc.
			 * a good enough reason to do exit quickly? */
			upslogx(LOG_WARNING,
				"Note that 'exit_flag' was raised by a "
				"signal, so this process will not in fact "
				"wait that long");
		}

		/* Technically, here we sleep until SIGTERM or poweroff,
		 * or in case of initially positive shutdownexitdelay --
		 * when it counts down to zero.
		 */
		do {
			utype_t	*ups;
			char	temp[SMALLBUF];
			long	maxlogins = 0, logins = 0;

			upsnotify(NOTIFY_STATE_WATCHDOG, NULL);

			upsdebugx(3, "%s: ping data server(s) for this client to remain not-timed-out", __func__);

#ifndef WIN32
			/* reap children (e.g. notify) that have exited */
			waitpid(-1, NULL, WNOHANG);
#endif

			/* Contact the data server(s) regularly so this
			 * client is not assumed dead while looping */
			for (ups = firstups; ups != NULL && !exit_flag; ups = (utype_t *)ups->next) {
				set_alarm();

				if (get_var(ups, "numlogins", temp, sizeof(temp)) >= 0) {
					logins = strtol(temp, (char **)NULL, 10);

					if (logins > maxlogins)
						maxlogins = logins;
				}

				clear_alarm();
			}

			/* Countdown is not exactly a timer (pinging can take time) */
			if (shutdownexitdelay > 0) {
				time(&now);
				if (difftime(now, start) > shutdownexitdelay) {
					upsdebugx(3, "%s: SHUTDOWNEXIT timeout expired", __func__);
					break;
				}
			}
			sleep(1);
		} while (!exit_flag && shutdownexitdelay != 0);
	}

	upsdebugx(1, "%s: current exit_flag=%i", __func__, exit_flag);
	upslogx(LOG_WARNING, "Exiting upsmon program after initiating shutdown");
	exit(EXIT_SUCCESS);
}

/* set forced shutdown flag so other upsmons know what's going on here */
static void setfsd(utype_t *ups)
{
	char	buf[SMALLBUF];
	ssize_t	ret;

	/* this shouldn't happen */
	if (!ups->upsname) {
		upslogx(LOG_ERR, "setfsd: programming error: no UPS name set [%s]",
			ups->sys);
		return;
	}

	upsdebugx(2, "Setting FSD on UPS %s", ups->sys);

	snprintf(buf, sizeof(buf), "FSD %s\n", ups->upsname);

	ret = upscli_sendline(&ups->conn, buf, strlen(buf));

	if (ret < 0) {
		upslogx(LOG_ERR, "FSD set on UPS %s failed: %s", ups->sys,
			upscli_strerror(&ups->conn));
		return;
	}

	ret = upscli_readline(&ups->conn, buf, sizeof(buf));

	if (ret < 0) {
		upslogx(LOG_ERR, "FSD set on UPS %s failed: %s", ups->sys,
			upscli_strerror(&ups->conn));
		return;
	}

	if (!strncmp(buf, "OK", 2)) {
		upsdebugx(1, "%s: data server confirmed setting FSD for UPS [%s]", __func__, ups->sys);

		/* Let NOTIFYCMD (if any) know, and have a chance to react */
		if (ups->lastfsdnotify) {
			/* e.g. upsd was still alive with a latched FSD
			 * status when this upsmon instance started */
			upsdebugx(2, "%s: not notifying about FSD for UPS [%s] because it was recently reported already", __func__, ups->sys);
		} else {
			time(&(ups->lastfsdnotify));
			do_notify(ups, NOTIFY_FSD, NULL);
		}
		return;
	}

	/* protocol error: upsd said something other than "OK" */
	upslogx(LOG_ERR, "FSD set on UPS %s failed: %s", ups->sys, buf);
}

#ifndef WIN32
/* handler for alarm when getupsvarfd times out */
static void read_timeout(int sig)
{
	NUT_UNUSED_VARIABLE(sig);

	/* don't do anything here, just return */
}
#endif	/* !WIN32 */

static void set_alarm(void)
{
#ifndef WIN32
	struct timeval tv;
	upscli_get_default_connect_timeout(&tv);
	if (tv.tv_sec == 0) {
		return;
	}
	sa.sa_handler = read_timeout;
	sigaction(SIGALRM, &sa, NULL);
	alarm(tv.tv_sec);
#else	/* WIN32 */
	NUT_WIN32_INCOMPLETE_MAYBE_NOT_APPLICABLE();
#endif	/* WIN32 */
}

static void clear_alarm(void)
{
#ifndef WIN32
# if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_STRICT_PROTOTYPES)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wstrict-prototypes"
# endif
	signal(SIGALRM, SIG_IGN);
# if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_STRICT_PROTOTYPES)
#  pragma GCC diagnostic pop
# endif
	alarm(0);
#else	/* WIN32 */
	NUT_WIN32_INCOMPLETE_MAYBE_NOT_APPLICABLE();
#endif	/* WIN32 */
}

/* Callers which supply a reason report query errors themselves. */
static int get_var_with_reason(utype_t *ups, const char *var, char *buf,
	size_t bufsize, const char **reason)
{
	int	ret;
	size_t	numq, numa;
	const	char	*query[4];
	char	**answer;

	/* this shouldn't happen */
	if (!ups->upsname) {
		upslogx(LOG_ERR, "get_var: programming error: no UPS name set [%s]",
			ups->sys);
		return -1;
	}

	numq = 0;

	if (!strcmp(var, "numlogins")) {
		query[0] = "NUMLOGINS";
		query[1] = ups->upsname;
		numq = 2;
	}
	else
	if (!strcmp(var, "status")) {
		query[0] = "VAR";
		query[1] = ups->upsname;
		query[2] = "ups.status";
		numq = 3;
	}
	else
	if (!strcmp(var, "buzzword")) {
		query[0] = "VAR";
		query[1] = ups->upsname;
		query[2] = "ups.mode.buzzwords";
		numq = 3;
	}
	else
	if (!strcmp(var, "X-buzzword")) {
		query[0] = "VAR";
		query[1] = ups->upsname;
		query[2] = "experimental.ups.mode.buzzwords";
		numq = 3;
	}
	else
	if (!strcmp(var, "alarm")) {
		/* Opaque string */
		query[0] = "VAR";
		query[1] = ups->upsname;
		query[2] = "ups.alarm";
		numq = 3;
	}

	if (numq == 0) {
		upslogx(LOG_ERR, "get_var: programming error: var=%s", var);
		return -1;
	}

	upsdebugx(3, "%s: %s / %s", __func__, ups->sys, var);

	ret = upscli_get(&ups->conn, numq, query, &numa, &answer);

	if (ret < 0) {
		if (reason) {
			*reason = upscli_strerror(&ups->conn);
			return -1;
		}

		/* detect old upsd */
		if (upscli_upserror(&ups->conn) == UPSCLI_ERR_UNKCOMMAND) {

			upslogx(LOG_ERR, "UPS [%s]: Too old to monitor",
				ups->sys);
			return -1;
		}

		/* some other error */
		return -1;
	}

	/* Do not accept a missing, extra or truncated login count. */
	if (!strcmp(var, "numlogins")
	 && (numa != numq + 1 || strlen(answer[numq]) >= bufsize))
		return -1;

	if (numa < numq) {
		upslogx(LOG_ERR, "%s: Error: insufficient data "
			"(got %" PRIuSIZE " args, need at least %" PRIuSIZE ")",
			var, numa, numq);
		return -1;
	}

	snprintf(buf, bufsize, "%s", answer[numq]);
	return 0;
}

static int get_var(utype_t *ups, const char *var, char *buf, size_t bufsize)
{
	return get_var_with_reason(ups, var, buf, bufsize, NULL);
}

/* Called by upsmon which is the primary on some UPS(es) to wait
 * until all secondaries log out from it on the shared upsd server
 * or the HOSTSYNC timeout expires
 */
static void sync_secondaries(void)
{
	utype_t	*ups;
	/* Reject overlong counts even if the network line was truncated.
	 * One decimal digit per bit is ample for the server's int. */
	char	temp[sizeof(int) * CHAR_BIT + 1];
	time_t	start, now;
	int	logins, waiting, reported = 0;
	size_t	count = 0;

	/* NOTE: This method typically runs in the unprivileged child
	 * sub-process, unless we do not use_pipe and run as a monolith.
	 */
	if (hostsync <= 0)
		return;

	time(&start);

	for (;;) {
		waiting = 0;
		count++;

		upsnotify(NOTIFY_STATE_WATCHDOG, NULL);

		for (ups = firstups; ups != NULL; ups = (utype_t *)ups->next) {

			/* only check login count on devices we are the primary for */
			const char	*reason = "invalid NUMLOGINS response";

			if (!flag_isset(ups->status, ST_PRIMARY))
				continue;

			/* Do not start another query once the wait has expired. */
			time(&now);
			if (difftime(now, start) > hostsync)
				goto expired;

			set_alarm();
			if (get_var_with_reason(ups, "numlogins", temp, sizeof(temp), &reason) < 0
			 || temp[0] < '0' || temp[0] > '9'
			 || !str_to_int_strict(temp, &logins, 10)) {
				/* An unavailable count does not confirm a logout. */
				if (!reported) {
					upslogx(LOG_WARNING, "Cannot determine login count for UPS [%s] (%s), waiting for secondaries",
						ups->sys, reason);
					reported = 1;
				}
				waiting = 1;
			} else {
				/* Only discount our own login if it succeeded. */
				if (logins > flag_isset(ups->status, ST_LOGIN))
					waiting = 1;
				upsdebugx(3, "%s: UPS [%s] has %d logins", __func__, ups->sys, logins);
			}
			clear_alarm();
		}

		upsnotify(NOTIFY_STATE_WATCHDOG, NULL);

		/* All primary UPSes must be accounted for in the same round. */
		/* TO THINK: how about redundant setups with several primary-mode
		 * clients managing an UPS, or possibly different UPSes, with the
		 * same upsd? */
		if (!waiting)
			return;

		/* after HOSTSYNC seconds, assume secondaries are stuck - and bail */
		time(&now);

		if (difftime(now, start) > hostsync)
			break;

		if (count == 1) {
			do_notify(NULL, NOTIFY_SHUTDOWN_HOSTSYNC, NULL);
		}

		usleep(250000);
	}

expired:
	upslogx(LOG_INFO, "Host sync timer expired, forcing shutdown");
}

static void forceshutdown(void)
	__attribute__((noreturn));

static void forceshutdown(void)
{
	utype_t	*ups;
	int	isaprimary = 0;

	/* NOTE: This method typically runs in the unprivileged child
	 * sub-process, unless we do not use_pipe and run as a monolith.
	 * It can block for a while or forever (depending on SHUTOWNEXIT
	 * and HOSTSYNC settings), otherwise it exits the (child part of)
	 * upsmon daemon by calling doshutdown().
	 */
	upsdebugx(1, "Shutting down any UPSes in PRIMARY mode...");
	upsdebugx(2, "%s: For this system, timing options: "
		"SHUTDOWNEXIT=%d HOSTSYNC=%d FINALDELAY=%u DEADTIME=%d; "
		"flags: USERFSD=%d EXIT_FLAG=%d USE_PIPE=%d",
		__func__, shutdownexitdelay, hostsync, finaldelay, deadtime,
		userfsd, exit_flag, use_pipe);

	/* set FSD on any "primary" UPS entries (forced shutdown in progress) */
	for (ups = firstups; ups != NULL; ups = (utype_t *)ups->next)
		if (flag_isset(ups->status, ST_PRIMARY)) {
			isaprimary = 1;
			upsdebugx(2, "%s: tell data server to setfsd(%s@%s)",
				__func__, NUT_STRARG(ups->upsname),
				NUT_STRARG(ups->hostname));
			setfsd(ups);
		}

	/* if we're not a primary on anything, we should shut down now */
	if (!isaprimary) {
		upsdebugx(1, "This system is not a primary for any device, shutting down now...");
		doshutdown();
	}

	/* we must be the primary now */
	upsdebugx(1, "This system is a primary for some device(s); waiting (up to HOSTSYNC=%d seconds) for secondaries to logout...", hostsync);
	sync_secondaries();

	upsdebugx(1, "HOSTSYNC timeout expired or all the secondaries are gone, so shutting down this primary system now...");
	doshutdown();
}

static int is_ups_critical(utype_t *ups)
{
	time_t	now;

	/* FSD = the primary is forcing a shutdown, or a driver forwarded the flag
	 * from a smarter UPS depending on vendor protocol, ability and settings
	 * (e.g. is charging but battery too low to guarantee safety to the load)
	 */
	if (flag_isset(ups->status, ST_FSD))
		return 1;

	/* Used in a number of clauses below */
	time(&now);

	if (ups->commstate == 0) {
		/* Note: ECO mode not considered easily fatal here */

		if (flag_isset(ups->status, ST_TRIM)) {
			upslogx(LOG_WARNING,
				"UPS [%s] was last known to be "
				"trimming incoming voltage "
				"and currently is not communicating, "
				"but we make no assumptions if it is dead now",
				ups->sys);
		}

		if (flag_isset(ups->status, ST_BOOST)) {
			upslogx(LOG_WARNING,
				"UPS [%s] was last known to be "
				"boosting incoming voltage "
				"and currently is not communicating, "
				"but we make no assumptions if it is dead now",
				ups->sys);
		}

		if (ups->overstate == 1
			|| flag_isset(ups->status, ST_OVER)) {
				if (overdurationtime >= 0) {
					if (now > 0 && (now - ups->oversince < overdurationtime)) {
						upslogx(LOG_WARNING,
							"UPS [%s] was last known to be overloaded "
							"for %" PRIiMAX " sec out of %d sec threshold "
							"and currently is not communicating, just so you "
							"know (waiting for OVERDURATION to elapse)",
							ups->sys,
							(intmax_t)(now - ups->oversince),
							overdurationtime);
					} else {
						upslogx(LOG_WARNING,
							"UPS [%s] was last known to be overloaded "
							"for longer than the set threshold of %d sec "
							"and is still not communicating, assuming dead",
							ups->sys,
							overdurationtime);
						return 1;
					}
				} else {
					upslogx(LOG_WARNING,
						"UPS [%s] was last known to be overloaded "
						"and currently is not communicating, "
						"but we make no assumptions if it is dead now",
						ups->sys);
				}
		}

		if (ups->alarmstate == 1
		|| flag_isset(ups->status, ST_ALARM)) {
			if (alarmcritical == 1) {
				upslogx(LOG_WARNING,
					"UPS [%s] was last known to be in an ALARM state "
					"and currently is not communicating, assuming dead. "
					"If this is in error and causes unwanted shutdowns, "
					"consider disabling the upsmon ALARMCRITICAL option.",
					ups->sys);
				return 1;
			} else {
				upsdebugx(1,
					"UPS [%s] was last known to be in an ALARM state "
					"and currently is not communicating. It is not assumed "
					"dead as the upsmon ALARMCRITICAL option was disabled.",
					ups->sys);
			}
		}

		if (flag_isset(ups->status, ST_CAL)) {
			upslogx(LOG_WARNING,
				"UPS [%s] was last known to be calibrating "
				"and currently is not communicating, assuming dead",
				ups->sys);
			return 1;
		}

		if (ups->bypassstate == 1
		|| flag_isset(ups->status, ST_BYPASS)) {
			upslogx(LOG_WARNING,
				"UPS [%s] was last known to be on BYPASS "
				"and currently is not communicating, assuming dead",
				ups->sys);
			return 1;
		}

		if (ups->offstate == 1
		|| (offdurationtime >= 0 && flag_isset(ups->status, ST_OFF))) {
			upslogx(LOG_WARNING,
				"UPS [%s] was last known to be (administratively) OFF "
				"and currently is not communicating, assuming dead",
				ups->sys);
			return 1;
		}

		if (ups->linestate == 0) {
			/* Just a message for post-mortem troubleshooting:
			 * no flag flips, no return values issued just here
			 * (note the message is likely to appear on every
			 * cycle when the communications are down, to help
			 * track when this was the case; no log throttling).
			 */
			upsdebugx(1,
				"UPS [%s] was last known to be not fully online "
				"and currently is not communicating, just so you "
				"know (waiting for DEADTIME to elapse)",
				ups->sys);
		}
	}

	/* administratively OFF (long enough, see OFFDURATION) */
	if (flag_isset(ups->status, ST_OFF) && offdurationtime >= 0
	&& ups->offstate == 1) {
		upslogx(LOG_WARNING,
			"UPS [%s] is reported as (administratively) OFF",
			ups->sys);
		upsdebugx(1, "UPS [%s] is now critical being OFF for too long. In case of persisting unwanted shutdowns, consider disabling the upsmon 'OFFDURATION' option.", ups->sys);
		return 1;
	}

	/* not OB or not LB = not critical yet */
	if ((!flag_isset(ups->status, ST_ONBATT))
	|| (!flag_isset(ups->status, ST_LOWBATT))
	) {
		if (ups->oblbsince > 0) {
			upslogx(LOG_WARNING,
				"%s: seems that UPS [%s] returned from OB+LB "
				"state now after spending %" PRIiMAX
				" seconds in it",
				__func__, ups->upsname,
				(intmax_t)(now - ups->oblbsince));
			ups->oblbsince = 0;

			if (flag_isset(ups->status, ST_ONBATT))
				sleepval = pollfreqalert;
			else
				sleepval = pollfreq;
		}
		return 0;
	}

	/* must be OB+LB now */

	/* if UPS is calibrating, don't declare it critical */
	/* FIXME: Consider UPSes where we can know if they have other power
	 * circuits (bypass, etc.) and whether those do currently provide
	 * wall power to the host - and that we do not have both calibration
	 * and a real outage, when we still should shut down right now.
	 */
	if (flag_isset(ups->status, ST_CAL)) {
		upslogx(LOG_WARNING, "%s: seems that UPS [%s] is OB+LB now, but "
			"it is also calibrating - not declaring a critical state",
			__func__, ups->upsname);
		return 0;
	}

	if (oblbdurationtime > 0) {
		/* User configured this upsmon instance to delay
		 * issuing or processing FSD alerts */
		if (ups->oblbsince < 1 && now > 0) {
			/* We would bump polling frequency if needed,
			 * to check the UPS state as soon as needed
			 * to see if this requested OB+LB duration
			 * has elapsed (every 1 sec in extreme case).
			 * Using GCD algorithm inspired by
			 *   https://www.programiz.com/c-programming/examples/hcf-gcd
			 */
			int n1 = (pollfreqalert > 0) ? pollfreqalert : 1;
			int n2 = (oblbdurationtime > 0) ? oblbdurationtime : 1;

			/* Find GCD: */
			while (n1 != n2) {
				if (n1 > n2)
					n1 -= n2;
				else
					n2 -= n1;
			}
			sleepval = (n1 > 0) ? n1 : 1;

			upslogx(LOG_WARNING,
				"%s: seems that UPS [%s] is OB+LB now, "
				"but OBLBDURATION=%d - not declaring "
				"a critical state just now, but will "
				"bump the polling rate to %u (from "
				"POLLFREQALERT=%u) and wait to see "
				"if this situation dissipates soon",
				__func__, ups->upsname,
				oblbdurationtime,
				sleepval,
				pollfreqalert);

			if (!flag_isset(ups->status, ST_PRIMARY)
			&& hostsync > oblbdurationtime
			) {
				upslogx(LOG_WARNING,
					"%s: HOSTSYNC=%d exceeds OBLBDURATION "
					"and would be effectively ignored on "
					"this secondary upsmon client system",
					__func__, hostsync);
			}

			ups->oblbsince = now;

			return 0;
		}

		/* Already looping in OB LB duration? */
		if (now > 0 && (now - ups->oblbsince < oblbdurationtime)) {
			upslogx(LOG_WARNING,
				"%s: seems that UPS [%s] is still "
				"OB+LB for %" PRIiMAX " sec out of %d delay",
				__func__, ups->upsname,
				(intmax_t)(now - ups->oblbsince),
				oblbdurationtime);
			return 0;
		}

		upslogx(LOG_WARNING,
			"%s: seems that UPS [%s] is still "
			"OB+LB for %" PRIiMAX " sec out of %d delay - "
			"proceeding with shutdown alerts",
			__func__, ups->upsname,
			(intmax_t)(now - ups->oblbsince),
			oblbdurationtime);

		/* Timer expired, fall through to raise FSD on this primary
		 * or handle it on the secondary */
	}

	/* if we're a primary, declare it critical so we set FSD on it */
	if (flag_isset(ups->status, ST_PRIMARY)) {
		return 1;
	}

	/* We must be a secondary now, in OB+LB situation, and
	 * FSD isn't set - so the primary hasn't seen it yet.
	 * Give the primary up to HOSTSYNC seconds to report it
	 * before commencing to shut down this secondary system
	 * anyway.
	 */
	if ((now - ups->lastnoncrit) > hostsync) {
		upslogx(LOG_WARNING, "Giving up on the primary for UPS [%s] "
			"after %d sec since last comms",
			ups->sys, (int)(now - ups->lastnoncrit));
		return 1;
	}

	/* secondary: there's still time left, maybe OB+LB will go away next
	 * time we look? */
	return 0;
}

/* recalculate the online power value and see if things are still OK */
static void recalc(void)
{
	utype_t	*ups;
	unsigned int	val_ol = 0;
	time_t	now;

	time(&now);
	ups = firstups;
	while (ups != NULL) {
		/* promote dead UPSes that were last known OB to OB+LB */
		if ((now - ups->lastpoll) > deadtime)
			if (flag_isset(ups->status, ST_ONBATT)) {
				upsdebugx(1, "Promoting dead UPS: %s", ups->sys);
				setflag(&ups->status, ST_LOWBATT);
			}

		/* note: we assume that a UPS that isn't critical must be OK *
		 *                                                           *
		 * this means a UPS we've never heard from is assumed OL     *
		 * whether this is really the best thing to do is undecided  */

		/* crit = (FSD) || (OB & LB) > HOSTSYNC seconds || (CAL || BYPASS || ALARM || OFF) && nocomms */
		/* Note: ECO mode not considered easily fatal here */
		if (is_ups_critical(ups))
			upsdebugx(1, "Critical UPS: %s", ups->sys);
		else
			val_ol += ups->pv;

		ups = (utype_t *)ups->next;
	}

	upsdebugx(3, "Current power value: %u", val_ol);
	upsdebugx(3, "Minimum power value: %u", minsupplies);

	/* Note that a monitoring-only upsmon instance would have MINSUPPLIES 0
	 * and so would never see a smaller amount of healthily online UPSes */
	if (val_ol < minsupplies) {
		upslogx(LOG_WARNING, "Too few UPS(es) are healthy (%u<%u), "
			"initiating forced shutdown",
			val_ol, minsupplies);
		forceshutdown();
	}
}

static void ups_low_batt(utype_t *ups)
{
	if (flag_isset(ups->status, ST_LOWBATT)) { 	/* no change */
		upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
		return;
	}

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* must have changed from !LB to LB, so notify */

	do_notify(ups, NOTIFY_LOWBATT, NULL);
	setflag(&ups->status, ST_LOWBATT);
}

static void upsreplbatt(utype_t *ups)
{
	time_t	now;

	time(&now);

	if ((now - ups->lastrbwarn) > rbwarntime) {
		do_notify(ups, NOTIFY_REPLBATT, NULL);
		ups->lastrbwarn = now;
	}
}

static void ups_is_cal(utype_t *ups)
{
	if (flag_isset(ups->status, ST_CAL)) { 	/* no change */
		upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
		return;
	}

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* must have changed from !CAL to CAL, so notify */

	do_notify(ups, NOTIFY_CAL, NULL);
	setflag(&ups->status, ST_CAL);
}

static void ups_is_notcal(utype_t *ups)
{
	/* Called when CAL is NOT among known states */
	if (flag_isset(ups->status, ST_CAL)) {	/* actual change */
		do_notify(ups, NOTIFY_NOTCAL, NULL);
		clearflag(&ups->status, ST_CAL);
		try_restore_pollfreq(ups);
	}
}

static void ups_is_over(utype_t *ups)
{
	time_t	now;

	time(&now);

	if (flag_isset(ups->status, ST_OVER)) { 	/* no change */
		upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
		if (ups->oversince < 1) {
			/* Should not happen, but just in case */
			ups->oversince = now;
		}
		return;
	}

	if (overdurationtime >= 0) {
		sleepval = pollfreqalert;	/* bump up polling frequency */
	}

	ups->oversince = now;
	ups->overstate = 1;

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* must have changed from !OVER to OVER, so notify */

	do_notify(ups, NOTIFY_OVER, NULL);
	setflag(&ups->status, ST_OVER);
}

static void ups_is_notover(utype_t *ups)
{
	/* Called when OVER is NOT among known states */
	ups->oversince = 0;
	ups->overstate = 0;

	if (flag_isset(ups->status, ST_OVER)) {	/* actual change */
		do_notify(ups, NOTIFY_NOTOVER, NULL);
		clearflag(&ups->status, ST_OVER);
		try_restore_pollfreq(ups);
	}
}

static void ups_is_trim(utype_t *ups)
{
	if (flag_isset(ups->status, ST_TRIM)) { 	/* no change */
		upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
		return;
	}

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* must have changed from !TRIM to TRIM, so notify */

	do_notify(ups, NOTIFY_TRIM, NULL);
	setflag(&ups->status, ST_TRIM);
}

static void ups_is_nottrim(utype_t *ups)
{
	/* Called when TRIM is NOT among known states */
	if (flag_isset(ups->status, ST_TRIM)) {	/* actual change */
		do_notify(ups, NOTIFY_NOTTRIM, NULL);
		clearflag(&ups->status, ST_TRIM);
		try_restore_pollfreq(ups);
	}
}

static void ups_is_boost(utype_t *ups)
{
	if (flag_isset(ups->status, ST_BOOST)) { 	/* no change */
		upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
		return;
	}

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* must have changed from !BOOST to BOOST, so notify */

	do_notify(ups, NOTIFY_BOOST, NULL);
	setflag(&ups->status, ST_BOOST);
}

static void ups_is_notboost(utype_t *ups)
{
	/* Called when BOOST is NOT among known states */
	if (flag_isset(ups->status, ST_BOOST)) {	/* actual change */
		do_notify(ups, NOTIFY_NOTBOOST, NULL);
		clearflag(&ups->status, ST_BOOST);
		try_restore_pollfreq(ups);
	}
}

static void ups_fsd(utype_t *ups)
{
	if (flag_isset(ups->status, ST_FSD)) {		/* no change */
		upsdebugx(4, "%s: %s (no change)", __func__, ups->sys);
		return;
	}

	upsdebugx(3, "%s: %s (first time)", __func__, ups->sys);

	/* must have changed from !FSD to FSD, so notify; avoid duplicates though */

	if (!(ups->lastfsdnotify)) {
		time(&(ups->lastfsdnotify));
		do_notify(ups, NOTIFY_FSD, NULL);
	}
	setflag(&ups->status, ST_FSD);
}

/* cleanly close the connection to a given UPS */
static void drop_connection(utype_t *ups)
{
	if (ups->linestate == 1 && flag_isset(ups->status, ST_ONLINE))
		upsdebugx(2, "Dropping connection to UPS [%s], last seen as fully online.", ups->sys);
	else
		upsdebugx(2, "Dropping connection to UPS [%s], last seen as not fully online (might be considered critical later).", ups->sys);

	if(ups->offstate == 1 || flag_isset(ups->status, ST_OFF))
		upsdebugx(2, "Disconnected UPS [%s] was last seen in status OFF, this UPS might be considered critical later.", ups->sys);

	if(ups->bypassstate == 1 || flag_isset(ups->status, ST_BYPASS))
		upsdebugx(2, "Disconnected UPS [%s] was last seen in status BYPASS, this UPS might be considered critical later.", ups->sys);

	if (ups->alarmstate == 1 || flag_isset(ups->status, ST_ALARM)) {
		if (alarmcritical == 1)
			upsdebugx(2, "Disconnected UPS [%s] was last seen in status ALARM, this UPS might be considered critical later.", ups->sys);
		else
			upsdebugx(2, "Disconnected UPS [%s] was last seen in status ALARM.", ups->sys);
	}

	if(flag_isset(ups->status, ST_CAL))
		upsdebugx(2, "Disconnected UPS [%s] was last seen in status CAL, this UPS might be considered critical later.", ups->sys);

	if(flag_isset(ups->status, ST_OVER))
		upsdebugx(2, "Disconnected UPS [%s] was last seen in status OVER, this UPS might be considered critical later.", ups->sys);

	if(flag_isset(ups->status, ST_TRIM))
		upsdebugx(2, "Disconnected UPS [%s] was last seen in status TRIM, this UPS might be considered critical later.", ups->sys);

	if(flag_isset(ups->status, ST_BOOST))
		upsdebugx(2, "Disconnected UPS [%s] was last seen in status BOOST, this UPS might be considered critical later.", ups->sys);

	/* Note: ECO mode not considered easily fatal here */
	if(ups->ecostate == 1 || flag_isset(ups->status, ST_ECO))
		upsdebugx(2, "Disconnected UPS [%s] was last seen in status ECO.", ups->sys);

	ups->commstate = 0;

	/* forget poll-failure logging throttling */
	ups->pollfail_log_throttle_count = -1;
	ups->pollfail_log_throttle_state = UPSCLI_ERR_NONE;

	clearflag(&ups->status, ST_LOGIN);
	clearflag(&ups->status, ST_CLICONNECTED);

	upscli_disconnect(&ups->conn);
}

/* change some UPS parameters during reloading */
static void redefine_ups(utype_t *ups, unsigned int pv, const char *un,
		const char *pw, const char *managerialOption)
{
	ups->retain = 1;

	if (ups->pv != pv) {
		/* TOCHECK: We start a config loading loop with totalpv=0
		 * initially or in reload_conf(), and ignore duplicates
		 * in addups() unless reloading. If we reload a config
		 * with two definitions of same ups->sys name, will their
		 * power values be not ignored and add up? Should we
		 * subtract the older value from totalpv here? How do
		 * we differentiate (cookie?) first seeing an ups->sys
		 * which we knew about earlier during a reload_conf()
		 * from seeing it again? This is a somewhat rare case
		 * of self-inflicted pain, if it does even happen :)
		 */
		upslogx(LOG_INFO, "UPS [%s]: redefined power value to %u",
			ups->sys, pv);
		ups->pv = pv;
	}

	totalpv += ups->pv;

	if (ups->un) {
		if (strcmp(ups->un, un) != 0) {
			upslogx(LOG_INFO, "UPS [%s]: redefined username",
				ups->sys);

			free(ups->un);

			ups->un = xstrdup(un);

			/*
			 * if not logged in force a reconnection since this
			 * may have been redefined to make a login work
			 */

			if (!flag_isset(ups->status, ST_LOGIN)) {
				upslogx(LOG_INFO, "UPS [%s]: retrying connection",
					ups->sys);

				drop_connection(ups);
			}

		}	/* if (strcmp(ups->un, un) != 0) { */

	} else {

		/* adding a username? (going to new style MONITOR line) */

		if (un) {
			upslogx(LOG_INFO, "UPS [%s]: defined username",
				ups->sys);

			ups->un = xstrdup(un);

			/* possibly force reconnection - see above */

			if (!flag_isset(ups->status, ST_LOGIN)) {
				upslogx(LOG_INFO, "UPS [%s]: retrying connection",
					ups->sys);

				drop_connection(ups);
			}

		}	/* if (un) */
	}

	/* paranoia */
	if (!ups->pw)
		ups->pw = xstrdup("");	/* give it a bogus, but non-NULL one */

	/* obviously don't put the new password in the syslog... */
	if (strcmp(ups->pw, pw) != 0) {
		upslogx(LOG_INFO, "UPS [%s]: redefined password", ups->sys);

		free(ups->pw);
		ups->pw = xstrdup(pw);

		/* possibly force reconnection - see above */

		if (!flag_isset(ups->status, ST_LOGIN)) {
			upslogx(LOG_INFO, "UPS [%s]: retrying connection",
				ups->sys);

			drop_connection(ups);
		}
	}

	/* secondary|slave -> primary|master */
	if ( (   (!strcasecmp(managerialOption, "primary"))
	      || (!strcasecmp(managerialOption, "master"))  )
	     && (!flag_isset(ups->status, ST_PRIMARY))
	) {
		upslogx(LOG_INFO, "UPS [%s]: redefined as a primary", ups->sys);
		setflag(&ups->status, ST_PRIMARY);

		/* reset connection to ensure primary mode gets checked */
		drop_connection(ups);
		return;
	}

	/* primary|master -> secondary|slave */
	if ( (   (!strcasecmp(managerialOption, "secondary"))
	      || (!strcasecmp(managerialOption, "slave"))  )
	     && (flag_isset(ups->status, ST_PRIMARY))
	) {
		upslogx(LOG_INFO, "UPS [%s]: redefined as a secondary", ups->sys);
		clearflag(&ups->status, ST_PRIMARY);
		return;
	}
}

static void addups(int reloading, const char *sys, const char *pvs,
		const char *un, const char *pw, const char *managerialOption)
{
	unsigned int	pv;
	utype_t	*tmp, *last;
	long	lpv;

	/* the username is now required - no more host-based auth */

	if ((!sys) || (!pvs) || (!pw) || (!managerialOption) || (!un)) {
		upslogx(LOG_WARNING, "Ignoring invalid MONITOR line in %s!", configfile);
		upslogx(LOG_WARNING, "MONITOR configuration directives require five arguments.");
		return;
	}

	lpv = strtol(pvs, (char **) NULL, 10);

#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_UNREACHABLE_CODE) )
# pragma GCC diagnostic push
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_UNREACHABLE_CODE
# pragma GCC diagnostic ignored "-Wunreachable-code"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS
# pragma GCC diagnostic ignored "-Wtype-limits"
#endif
#ifdef HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE
# pragma GCC diagnostic ignored "-Wtautological-constant-out-of-range-compare"
#endif
#ifdef __clang__
# pragma clang diagnostic push
# pragma clang diagnostic ignored "-Wunreachable-code"
# pragma clang diagnostic ignored "-Wtautological-compare"
# pragma clang diagnostic ignored "-Wtautological-constant-out-of-range-compare"
#endif
	/* Different platforms, different sizes, none fits all... */
	if (lpv < 0 || (sizeof(long) > sizeof(unsigned int) && lpv > (long)UINT_MAX)) {
#ifdef __clang__
# pragma clang diagnostic pop
#endif
#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && ( (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TYPE_LIMITS) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_TAUTOLOGICAL_CONSTANT_OUT_OF_RANGE_COMPARE) || (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_UNREACHABLE_CODE) )
# pragma GCC diagnostic pop
#endif
		upslogx(LOG_WARNING, "UPS [%s]: ignoring invalid power value [%s]",
			sys, pvs);
		return;
	}
	pv = (unsigned int)lpv;

	last = tmp = firstups;

	while (tmp) {
		last = tmp;

		/* check for duplicates */
		if (!strcmp(tmp->sys, sys)) {
			if (reloading)
				redefine_ups(tmp, pv, un, pw, managerialOption);
			else
				upslogx(LOG_WARNING, "Warning: ignoring duplicate"
					" UPS [%s]", sys);
			return;
		}

		tmp = (utype_t *)tmp->next;
	}

	tmp = (utype_t *)xcalloc(1, sizeof(utype_t));
	/* TOTHINK: init (UPSCONN_t)tmp->conn struct fields too? */
	tmp->sys = xstrdup(sys);
	tmp->pv = pv;

	/* build this up so the user doesn't run with bad settings */
	totalpv += tmp->pv;

	tmp->un = xstrdup(un);

	tmp->pw = xstrdup(pw);
	tmp->status = 0;
	tmp->status_tokens = NULL;
	tmp->retain = 1;

	/* ignore initial COMMOK, ONLINE, etc. by default */
	tmp->commstate = -1;
	tmp->linestate = -1;
	tmp->offstate = -1;
	tmp->bypassstate = -1;
	tmp->ecostate = -1;
	tmp->alarmstate = -1;
	tmp->overstate = -1;

	/* forget poll-failure logging throttling */
	tmp->pollfail_log_throttle_count = -1;
	tmp->pollfail_log_throttle_state = UPSCLI_ERR_NONE;

	tmp->lastpoll = 0;
	tmp->lastnoncrit = 0;
	tmp->lastrbwarn = 0;
	tmp->lastncwarn = 0;

	tmp->lastfsdnotify = 0;

	tmp->offsince = 0;
	tmp->oblbsince = 0;
	tmp->oversince = 0;

	if (   (!strcasecmp(managerialOption, "primary"))
	    || (!strcasecmp(managerialOption, "master"))  ) {
		setflag(&tmp->status, ST_PRIMARY);
	}

	tmp->next = NULL;

	if (last)
		last->next = tmp;
	else
		firstups = tmp;

	/* Negative debug value may be set by help() to be really quiet */
	if (nut_debug_level > -1) {
		if (tmp->pv)
			upslogx(LOG_INFO, "UPS: %s (%s) (power value %u)", tmp->sys,
				flag_isset(tmp->status, ST_PRIMARY) ? "primary" : "secondary",
				tmp->pv);
		else
			upslogx(LOG_INFO, "UPS: %s (monitoring only)", tmp->sys);
	}

	tmp->upsname = tmp->hostname = NULL;

	if (upscli_splitname(tmp->sys, &tmp->upsname, &tmp->hostname,
		&tmp->port) != 0
	) {
		if (nut_debug_level > -1) {
			upslogx(LOG_ERR, "Error: unable to split UPS name [%s]",
				tmp->sys);
		}
	}

	if (!tmp->upsname && nut_debug_level > -1)
		upslogx(LOG_WARNING, "Warning: UPS [%s]: no upsname set!",
			tmp->sys);
}

static void set_notifymsg(const char *name, const char *msg)
{
	int	i;

	for (i = 0; notifylist[i].name != NULL; i++) {
		if (!strcasecmp(notifylist[i].name, name)) {
			free(notifylist[i].msg);
			notifylist[i].msg = xstrdup(msg);
			return;
		}
	}

	upslogx(LOG_WARNING, "'%s' is not a valid notify event name", name);
}

static void set_notifyflag(const char *ntype, char *flags)
{
	int	i, pos;
	char	*ptr, *tmp;

	/* find ntype */

	pos = -1;
	for (i = 0; notifylist[i].name != NULL; i++) {
		if (!strcasecmp(notifylist[i].name, ntype)) {
			pos = i;
			break;
		}
	}

	if (pos == -1) {
		upslogx(LOG_WARNING, "Warning: invalid notify type [%s]", ntype);
		return;
	}

	ptr = flags;

	/* zero existing flags */
	notifylist[pos].flags = 0;

	while (ptr) {
		int	newflag;

		tmp = strchr(ptr, '+');
		if (tmp)
			*tmp++ = '\0';

		newflag = 0;

		if (!strcmp(ptr, "SYSLOG"))
			newflag = NOTIFY_SYSLOG;
		if (!strcmp(ptr, "WALL"))
			newflag = NOTIFY_WALL;
		if (!strcmp(ptr, "EXEC"))
			newflag = NOTIFY_EXEC;
		if (!strcmp(ptr, "IGNORE"))
			newflag = NOTIFY_IGNORE;

		if (newflag)
			notifylist[pos].flags |= newflag;
		else
			upslogx(LOG_WARNING, "Invalid notify flag: [%s]", ptr);

		ptr = tmp;
	}
}

/* in split mode, the parent doesn't hear about reloads */
static void checkmode(char *cfgentry, char *oldvalue, char *newvalue,
			int reloading)
{
	/* nothing to do if in "all as root" mode */
	if (use_pipe == 0)
		return;

	/* it's ok if we're not reloading yet
	 * or "almost-fake" loading to show help()
	 */
	if (reloading < 1)
		return;

	/* also nothing to do if it didn't change */
	if ((oldvalue) && (newvalue)) {
		if (!strcmp(oldvalue, newvalue))
			return;
	}

	/* otherwise, yell at them */
	upslogx(LOG_WARNING, "Warning: %s redefined in split-process mode!",
		cfgentry);
	upslogx(LOG_WARNING, "You must restart upsmon for this change to work");
}

/* returns 1 if used, 0 if not, so we can complain about bogus configs */
static int parse_conf_arg(size_t numargs, char **arg)
{
	/* using up to arg[1] below */
	if (numargs < 2)
		return 0;

	/* NOTIFYCMD <cmd> [<arg1> [<arg2>...]] */
	if (!strcmp(arg[0], "NOTIFYCMD")) {
		size_t	i, l = 0;

		/* -1: the arg[0] is the configuration token */
		notifycmd_argc = numargs - 1;

		/* +1: the notifycmd_argv[notifycmd_argc] is the NULL sentinel */
		free(notifycmd_argv);
		notifycmd_argv = (char**)xcalloc(notifycmd_argc + 1, sizeof(char *));
		for (i = 1; i < numargs; i++) {
			/* +1: either a space follows, or '\0'
			 * +2: surrounding quotes
			 */
			l += strlen(arg[i]) + 3;
			notifycmd_argv[i - 1] = xstrdup(arg[i]);
		}
		notifycmd_argv[notifycmd_argc] = NULL;

		free(notifycmd_concat);
		notifycmd_concat = (char*)xcalloc(l + 2, sizeof(char));
		for (i = 1; i < numargs; i++) {
			snprintfcat(notifycmd_concat, l + 1, "'%s'%s",
				arg[i], i == numargs - 1 ? "" : " ");
		}

		upsdebugx(1, "%s: collected %s with %" PRIuSIZE " tokens: %s",
			__func__, arg[0], notifycmd_argc, NUT_STRARG(notifycmd_concat));

		if (notifycmd_argc > 0 && strchr(notifycmd_argv[0], ' ')) {
			/* NOTE: this may also be a path with spaces, more prominent on Windows or MacOS, probably */
			upslogx(LOG_WARNING, "%s: command '%s' contains spaces, be sure to pass any arguments as separately quoted tokens!",
				arg[0], notifycmd_argv[0]);
		}

		/* Handled OK */
		return 1;
	}

	/* SHUTDOWNCMD <cmd> [<arg1> [<arg2>...]] */
	if (!strcmp(arg[0], "SHUTDOWNCMD")) {
		/* Similar to NOTIFYCMD handling, but while there the first
		 * arg token MUST be the command/path name, here we allow
		 * arguments inside the single-token definition (or as some
		 * follow-up tokens). This impacts the shutdowncmd_concat
		 * value by NOT quoting the first (possibly only) token. */
		char	*shutdowncmd_concat_new = NULL;
		size_t	i, l = 0;

		/* -1: the arg[0] is the configuration token */
		shutdowncmd_argc = numargs - 1;

		/* +1: the shutdowncmd_argv[shutdowncmd_argc] is the NULL sentinel */
		free(shutdowncmd_argv);
		shutdowncmd_argv = (char**)xcalloc(shutdowncmd_argc + 1, sizeof(char *));
		for (i = 1; i < numargs; i++) {
			/* +1: either a space follows, or '\0'
			 * +2: surrounding quotes
			 */
			l += strlen(arg[i]) + 3;
			shutdowncmd_argv[i - 1] = xstrdup(arg[i]);
		}
		shutdowncmd_argv[shutdowncmd_argc] = NULL;

		/* For SHUTDOWNCMD we do not quote first (possibly only)
		 * token that may have a full command line scriptlet */
		shutdowncmd_concat_new = (char*)xcalloc(l + 2, sizeof(char));
		snprintf(shutdowncmd_concat_new, l + 1, "%s%s",
			shutdowncmd_argv[0], numargs == 2 ? "" : " ");
		for (i = 2; i < numargs; i++) {
			snprintfcat(shutdowncmd_concat_new, l + 1, "'%s'%s",
				arg[i], i == numargs - 1 ? "" : " ");
		}

		/* First check whether the old value is same as new and
		 * remains known to the other process, if appropriate;
		 * only then release the memory and replace the pointer.
		 */
		checkmode(arg[0], shutdowncmd_concat, shutdowncmd_concat_new, reload_flag);

		free(shutdowncmd_concat);
		shutdowncmd_concat = shutdowncmd_concat_new;

		upsdebugx(1, "%s: collected %s with %" PRIuSIZE " tokens: %s",
			__func__, arg[0], shutdowncmd_argc, NUT_STRARG(shutdowncmd_concat));

		/* Handled OK */
		return 1;
	}

	/* SHUTDOWNEXIT <boolean|number> */
	if (!strcmp(arg[0], "SHUTDOWNEXIT")) {
		if (!strcasecmp(arg[1], "on")
		||  !strcasecmp(arg[1], "yes")
		||  !strcasecmp(arg[1], "true")) {
			shutdownexitdelay = 0;
		} else
		if (!strcasecmp(arg[1], "off")
		||  !strcasecmp(arg[1], "no")
		||  !strcasecmp(arg[1], "false")) {
			shutdownexitdelay = -1;
		} else {
			if (!str_to_int(arg[1], &shutdownexitdelay, 10)) {
				upslogx(LOG_WARNING,
					"SHUTDOWNEXIT value not recognized, "
					"defaulting to 'yes'");
				shutdownexitdelay = 0;
			}
		}
		return 1;
	}

	/* POWERDOWNFLAG <fn> */
	if (!strcmp(arg[0], "POWERDOWNFLAG")) {
		checkmode(arg[0], powerdownflag, arg[1], reload_flag);

		free(powerdownflag);
#ifndef WIN32
		powerdownflag = xstrdup(arg[1]);
#else	/* WIN32 */
		powerdownflag = filter_path(arg[1]);
#endif	/* WIN32 */

		if (reload_flag == 0)
			upslogx(LOG_INFO, "Using power down flag file %s",
				arg[1]);

		return 1;
	}

	/* POLLFREQ <num> */
	if (!strcmp(arg[0], "POLLFREQ")) {
		int ipollfreq = atoi(arg[1]);
		if (ipollfreq < 0) {
			upsdebugx(0, "Ignoring invalid POLLFREQ value: %d", ipollfreq);
		} else {
			pollfreq = (unsigned int)ipollfreq;
		}
		return 1;
	}

	/* POLLFREQALERT <num> */
	if (!strcmp(arg[0], "POLLFREQALERT")) {
		int ipollfreqalert = atoi(arg[1]);
		if (ipollfreqalert < 0) {
			upsdebugx(0, "Ignoring invalid POLLFREQALERT value: %d", ipollfreqalert);
		} else {
			pollfreqalert = (unsigned int)ipollfreqalert;
		}
		return 1;
	}

	/* POLLFAIL_LOG_THROTTLE_MAX <num> */
	if (!strcmp(arg[0], "POLLFAIL_LOG_THROTTLE_MAX")) {
		int ipollfail_log_throttle_max = atoi(arg[1]);
		if (ipollfail_log_throttle_max < 0 || ipollfail_log_throttle_max == INT_MAX) {
			upsdebugx(0, "Ignoring invalid POLLFAIL_LOG_THROTTLE_MAX value: %d", ipollfail_log_throttle_max);
		} else {
			pollfail_log_throttle_max = ipollfail_log_throttle_max;
		}
		return 1;
	}

	/* OFFDURATION <num> */
	if (!strcmp(arg[0], "OFFDURATION")) {
		offdurationtime = atoi(arg[1]);
		return 1;
	}

	/* OVERDURATION <num> */
	if (!strcmp(arg[0], "OVERDURATION")) {
		overdurationtime = atoi(arg[1]);
		return 1;
	}

	/* OBLBDURATION <num> */
	if (!strcmp(arg[0], "OBLBDURATION")) {
		oblbdurationtime = atoi(arg[1]);
		if (oblbdurationtime < 1)
			oblbdurationtime = 0;
		return 1;
	}

	/* HOSTSYNC <num> */
	if (!strcmp(arg[0], "HOSTSYNC")) {
		hostsync = atoi(arg[1]);
		return 1;
	}

	/* DEADTIME <num> */
	if (!strcmp(arg[0], "DEADTIME")) {
		deadtime = atoi(arg[1]);
		return 1;
	}

	/* MINSUPPLIES <num> */
	if (!strcmp(arg[0], "MINSUPPLIES")) {
		int iminsupplies = atoi(arg[1]);
		if (iminsupplies < 0) {
			upsdebugx(0, "Ignoring invalid MINSUPPLIES value: %d", iminsupplies);
		} else {
			minsupplies = (unsigned int)iminsupplies;
		}
		return 1;
	}

	/* RBWARNTIME <num> */
	if (!strcmp(arg[0], "RBWARNTIME")) {
		rbwarntime = atoi(arg[1]);
		return 1;
	}

	/* NOCOMMWARNTIME <num> */
	if (!strcmp(arg[0], "NOCOMMWARNTIME")) {
		nocommwarntime = atoi(arg[1]);
		return 1;
	}

	/* FINALDELAY <num> */
	if (!strcmp(arg[0], "FINALDELAY")) {
		int ifinaldelay = atoi(arg[1]);
		if (ifinaldelay < 0) {
			upsdebugx(0, "Ignoring invalid FINALDELAY value: %d", ifinaldelay);
		} else {
			finaldelay = (unsigned int)ifinaldelay;
		}
		return 1;
	}

	/* RUN_AS_USER <userid> */
	if (!strcmp(arg[0], "RUN_AS_USER")) {
		free(run_as_user);
		run_as_user = xstrdup(arg[1]);
		return 1;
	}

	/* AUTHCONF (<path-to-file> | "default" | "none") */
	if (!strcmp(arg[0], "AUTHCONF")) {
		free(authconf_configured);
		authconf_configured = xstrdup(arg[1]);
		/* NOTE: We parse it after reading the default/legacy keywords, if any */
		return 1;
	}

	/* CERTPATH <path-to-dir> */
	if (!strcmp(arg[0], "CERTPATH")) {
		free(ac_default->certpath);
		ac_default->certpath = xstrdup(arg[1]);
		return 1;
	}

	/* CERTFILE <path-to-PEM-file> */
	if (!strcmp(arg[0], "CERTFILE")) {
		free(ac_default->certfile);
		ac_default->certfile = xstrdup(arg[1]);
		return 1;
	}

	/* CERTVERIFY (0|1) */
	if (!strcmp(arg[0], "CERTVERIFY")) {
		ac_default->certverify = atoi(arg[1]);
		return 1;
	}

	/* FORCESSL (0|1) */
	if (!strcmp(arg[0], "FORCESSL")) {
		ac_default->forcessl = atoi(arg[1]);
		return 1;
	}

	/* ALARMCRITICAL (0|1) */
	if (!strcmp(arg[0], "ALARMCRITICAL")) {
		alarmcritical = atoi(arg[1]);
		return 1;
	}

	/* DEBUG_MIN (NUM) */
	/* debug_min (NUM) also acceptable, to be on par with ups.conf */
	if (!strcasecmp(arg[0], "DEBUG_MIN")) {
		int lvl = -1; /* typeof common/common.c: int nut_debug_level */
		if ( str_to_int (arg[1], &lvl, 10) && lvl >= 0 ) {
			nut_debug_level_global = lvl;
		} else {
			upslogx(LOG_INFO, "WARNING : Invalid DEBUG_MIN value found in upsmon.conf global settings");
		}
		return 1;
	}

	/* using up to arg[2] below */
	if (numargs < 3)
		return 0;

	/* NOTIFYMSG <notify type> <replacement message> */
	if (!strcmp(arg[0], "NOTIFYMSG")) {
		set_notifymsg(arg[1], arg[2]);
		return 1;
	}

	/* NOTIFYFLAG <notify type> <flags> */
	if (!strcmp(arg[0], "NOTIFYFLAG")) {
		set_notifyflag(arg[1], arg[2]);
		return 1;
	}

	/* CERTIDENT <name> <passwd> */
	if (!strcmp(arg[0], "CERTIDENT")) {
		free(ac_default->certident);
		ac_default->certident = xstrdup(arg[1]);
		free(ac_default->certpasswd);
		ac_default->certpasswd = xstrdup(arg[2]);
		return 1;
	}

	/* using up to arg[4] below */
	if (numargs < 5)
		return 0;

	/* CERTHOST <hostname> <certname> (0|1) (0|1) */
	if (!strcmp(arg[0], "CERTHOST")) {
		char	*norm_sectname = NULL, *norm_host = NULL, *norm_port = NULL;
		upscli_authconf_t	*ac_host = NULL;

		if (upscli_split_authconf_section(arg[1], &norm_sectname, NULL, NULL, &norm_host, &norm_port) >= 0
			&& norm_host && norm_port && *norm_host && *norm_port
		) {
			ac_host = upscli_get_authconf_item(NULL, norm_host, norm_port, 1);
			upsdebugx(7, "%s: ac_host=%p ac_default=%p",
				__func__, (void*)ac_host, (void*)ac_default);

			/* CERTHOST for the same host name should not be repeated;
			 * but when we reload configs, the (only) already seen
			 * entry may be the automatically adjusted ac_default.
			 * In other cases, we should not change the ac_default.
			 */
			if (!ac_host || (ac_host == ac_default && !(reload_flag && ac_host->certhost && !strcmp(ac_host->certhost, arg[2]))))
				fatalx(EXIT_FAILURE, "Fatal error: unable to get host-specific authconf entry");

			free(ac_host->certhost);
			ac_host->certhost = xstrdup(arg[2]);
			ac_host->certverify = atoi(arg[3]);
			ac_host->forcessl = atoi(arg[4]);
		}

		/* Maybe a repeat that ends in a quick no-op, but better be sure */
		upscli_add_host_cert(arg[1], arg[2], atoi(arg[3]), atoi(arg[4]));
		free(norm_sectname);
		free(norm_host);
		free(norm_port);

		return 1;
	}

	if (!strcmp(arg[0], "MONITOR")) {
		/* original style: no username (only 5 args) */
		if (numargs == 5) {
			upslogx(LOG_ERR, "Unable to use old-style MONITOR line without a username");
			upslogx(LOG_ERR, "Convert it and add a username to upsd.users - see the documentation");

			fatalx(EXIT_FAILURE, "Fatal error: unusable configuration");
		}

		/* <sys> <pwrval> <user> <pw> ("primary"|"master" | "secondary"|"slave") */
		/* TOTHINK: save into authconf list as "[user@host{:port}]" sections?
		 *  ...Delay until after defaults and CERTHOSTs are all known? */
		addups(reload_flag, arg[1], arg[2], arg[3], arg[4], arg[5]);
		return 1;
	}

	/* didn't parse it at all */
	return 0;
}

/* called for fatal errors in parseconf like malloc failures */
static void upsmon_err(const char *errmsg)
{
	upslogx(LOG_ERR, "Fatal error in parseconf(%s): %s", configfile, errmsg);
}

static void loadconfig(void)
{
	PCONF_CTX_t	ctx;
	int	numerrors = 0;

	upsdebugx(1, "%s: %s %s", __func__,
		(reload_flag == 1) ? "Reloading" : "Loading",
		configfile);

	pconf_init(&ctx, upsmon_err);

	if (!pconf_file_begin(&ctx, configfile)) {
		pconf_finish(&ctx);

		if (reload_flag == 1) {
			upslog_with_errno(LOG_ERR, "Reload failed: %s", ctx.errmsg);
			return;
		}

		if (reload_flag == -1) {
			/* For help() */
			upsdebugx(1, "Load failed: %s", ctx.errmsg);
			return;
		}

		fatalx(EXIT_FAILURE, "%s", ctx.errmsg);
	}

	if (reload_flag == 1) {
		/* if upsmon.conf added or changed
		 * (or commented away) the debug_min
		 * setting, detect that */
		nut_debug_level_global = -1;

		if (pollfail_log_throttle_max >= 0) {
			utype_t	*ups;

			upslogx(LOG_INFO,
				"Forgetting POLLFAIL_LOG_THROTTLE_MAX=%d and "
				"resetting UPS error-state counters before "
				"a configuration reload",
				pollfail_log_throttle_max);
			pollfail_log_throttle_max = -1;

			/* forget poll-failure logging throttling, so that we
			 * rediscover the error-states and the counts involved
			 */
			ups = firstups;
			while (ups) {
				ups->pollfail_log_throttle_count = -1;
				ups->pollfail_log_throttle_state = UPSCLI_ERR_NONE;
				ups = (utype_t *)ups->next;
			}
		}

		/* TOTHINK: Close UPSes above, call this to close any active SSL
		 * contexts, and forget old SSL-related settings, before reload?
		 * Otherwise we pile up new entries but never forget old ones?
		 * And do not reload any new data for nutauth.conf (default or
		 * AUTHCONF-provided) file contents...
		 */
		/*upscli_cleanup();*/
	}

	while (pconf_file_next(&ctx)) {
		if (pconf_parse_error(&ctx)) {
			upslogx(LOG_ERR, "Parse error: %s:%d: %s",
				configfile, ctx.linenum, ctx.errmsg);
			numerrors++;
			continue;
		}

		if (ctx.numargs < 1)
			continue;

		if (!parse_conf_arg(ctx.numargs, ctx.arglist)) {
			unsigned int	i;
			char	errmsg[SMALLBUF];

			snprintf(errmsg, sizeof(errmsg),
				"%s line %d: invalid directive",
				configfile, ctx.linenum);

			for (i = 0; i < ctx.numargs; i++)
				snprintfcat(errmsg, sizeof(errmsg), " %s",
					ctx.arglist[i]);

			numerrors++;
			upslogx(LOG_WARNING, "%s", errmsg);
		}
	}

	if (reload_flag == 1) {
		if (nut_debug_level_global > -1) {
			upslogx(LOG_INFO,
				"Applying DEBUG_MIN %d from upsmon.conf",
				nut_debug_level_global);
			nut_debug_level = nut_debug_level_global;
		} else {
			/* DEBUG_MIN is absent or commented-away in ups.conf
			 * Negative value may be set by help() to be really quiet
			 */
			if (nut_debug_level_args > -1)
				upslogx(LOG_INFO,
					"Applying debug level %d from "
					"original command line arguments",
					nut_debug_level_args);
			nut_debug_level = nut_debug_level_args;
		}
		upscli_upslog_set_debug_level(nut_debug_level, nut_common_cookie());

		if (pollfail_log_throttle_max >= 0) {
			upslogx(LOG_INFO,
				"Applying POLLFAIL_LOG_THROTTLE_MAX %d from upsmon.conf",
				pollfail_log_throttle_max);
		}
	}

	if (reload_flag == 0) {
		/* FIXME: See also comment above, to support reloading AUTHCONF */
		/* NOTE: If there were legacy keywords in upsmon.conf,
		 * they would have been handled earlier to populate defaults
		 * and possibly CERTHOST-specific entries in the authconf list;
		 * loading a file now would at best populate any missing points.
		 */
		if (authconf_configured) {
			if (!strcmp(authconf_configured, "none")) {
				upsdebugx(1, "Using AUTHCONF='%s': skipping auth config", authconf_configured);
			} else if (!strcmp(authconf_configured, "default")) {
				upsdebugx(1, "Using AUTHCONF='%s': require a user or system provided file", authconf_configured);
				upscli_read_authconf_file(NULL, 1, -1);
			} else {
				upsdebugx(1, "Using configured auth config file: %s", authconf_configured);
				upscli_read_authconf_file(authconf_configured, 1, -1);
			}
		} else {
			upsdebugx(1, "Using best-effort auth config detection");
			upscli_read_authconf_file(NULL, 0, 1);
		}

		/* A file that was read replaced the list, including the
		 * global section which the legacy keywords had populated
		 * (FIXME: merge the file into it instead, as documented):
		 * point to the current one (or create it if the file had
		 * none), so a reload does not edit a freed entry */
		ac_default = upscli_get_authconf_item(NULL, NULL, NULL, 1);
		if (!ac_default) {
			fatalx(EXIT_FAILURE, "Fatal error: unable to get default authconf entry");
		}
	}

	/* FIXME: Per legacy behavior, we silently went on.
	 * Maybe should abort on unusable configs?
	 */
	if (numerrors) {
		upslogx(LOG_ERR, "Encountered %d config errors, those entries were ignored", numerrors);
	}

	pconf_finish(&ctx);

	/* TOTHINK: Should this warning be limited to non-WIN32 builds? */
	if (!powerdownflag) {
		int	is_primary = 0, is_fed = 0;
		utype_t	*ups;

		for (ups = firstups; ups != NULL; ups = (utype_t *)ups->next) {
			if (flag_isset(ups->status, ST_PRIMARY)) {
				is_primary = 1;
				if (ups->pv > 0) {
					is_fed = 1;
					break;
				}
			}
		}

		upslogx(LOG_WARNING, "No POWERDOWNFLAG value was configured in %s!",
			configfile);
		upslogx(LOG_INFO,
			"POWERDOWNFLAG should be a path to file that is normally "
			"writeable for root user, and remains at least readable "
			"late in shutdown after all unmounting completes.");

		if (is_primary)
			upslogx(LOG_WARNING, "This upsmon instance is PRIMARY "
				"for at least one device%s, but would not be able "
				"to arrange its power-cycling when needed, "
				"in the end of handling a power outage.\n"
				"In case of a power-race condition, this can "
				"leave your computer(s) indefinitely halted.",
				is_fed ? " that feeds it" : "");
		else
			upslogx(LOG_WARNING, "This upsmon instance is not a "
				"PRIMARY for any device, so this can be of "
				"little concern unless other shutdown routines "
				"on your system also consult it to act fast "
				"during an outage.");
	}
}

#ifndef WIN32
/* SIGPIPE handler */
static void sigpipe(int sig)
{
	upsdebugx(1, "SIGPIPE: dazed and confused, but continuing after signal %i...", sig);
}
#endif	/* !WIN32 */

/* SIGQUIT, SIGTERM handler */
static void set_exit_flag(int sig)
{
	upslogx(LOG_INFO, "Signal %d: User requested EXIT", sig);
	exit_flag = sig;
}

static void ups_free(utype_t *ups)
{
	free(ups->sys);
	free(ups->upsname);
	free(ups->hostname);
	free(ups->un);
	free(ups->pw);

	/* We usually free and nullify these as we have no use for them,
	 * but if something remains (had active alert etc.) - do it here: */
	if (ups->status_tokens) {
		state_infofree(ups->status_tokens);
		ups->status_tokens = NULL;
	}

	free(ups);
}

static void upsmon_cleanup(void)
{
	size_t	i;
	utype_t	*utmp, *unext;

	/* Flush *our* output before possibly failing in third-party code
	 * (e.g. SSL libs), so client consumers have a chance to see it */
	fflush(stdout);
	fflush(stderr);

	/* close all fds */
	utmp = firstups;

	while (utmp) {
		unext = (utype_t *)utmp->next;

		drop_connection(utmp);
		ups_free(utmp);

		utmp = unext;
	}

	free(run_as_user);
	run_as_user = NULL;
	free(shutdowncmd_concat);
	shutdowncmd_concat = NULL;
	free(notifycmd_concat);
	notifycmd_concat = NULL;
	free(powerdownflag);
	powerdownflag = NULL;
	free(configfile);
	configfile = NULL;

	free(authconf_configured);
	authconf_configured = NULL;

	if (shutdowncmd_argv) {
		for (i = 0; i < shutdowncmd_argc; i++) {
			free(shutdowncmd_argv[i]);
		}
		free(shutdowncmd_argv);
		shutdowncmd_argv = NULL;
	}

	if (notifycmd_argv) {
		for (i = 0; i < notifycmd_argc; i++) {
			free(notifycmd_argv[i]);
		}
		free(notifycmd_argv);
		notifycmd_argv = NULL;
	}

	for (i = 0; notifylist[i].name != NULL; i++) {
		free(notifylist[i].msg);
		notifylist[i].msg = NULL;
	}

	fflush(stdout);
	fflush(stderr);

	upscli_cleanup();

#ifdef WIN32
	if(mutex != INVALID_HANDLE_VALUE) {
		ReleaseMutex(mutex);
		CloseHandle(mutex);
	}
#endif	/* WIN32 */
}

static void user_fsd(int sig)
{
	upslogx(LOG_INFO, "Signal %d: User requested FSD", sig);
	userfsd = 1;

	/* Tell the sleep() in main-loop to end early; somehow
	 * this does get honoured as an immediate interruption
	 * (at least on Linux). Gets reset to 0 in the end of
	 * main loop. */
	exit_flag = -1;
}

static void set_reload_flag(int sig)
{
	NUT_UNUSED_VARIABLE(sig);

	upslogx(LOG_INFO, "Signal %d: User requested RELOAD", sig);
	reload_flag = 1;
}

/* install handlers for a few signals */
static void setup_signals(void)
{
#ifndef WIN32
	sigemptyset(&nut_upsmon_sigmask);
	sa.sa_mask = nut_upsmon_sigmask;
	sa.sa_flags = 0;

	sa.sa_handler = sigpipe;
	sigaction(SIGPIPE, &sa, NULL);

	sa.sa_handler = set_exit_flag;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGQUIT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);

	/* deal with the ones from userspace as well */

	sa.sa_handler = user_fsd;
	sigaction(SIGCMD_FSD, &sa, NULL);

	sa.sa_handler = set_reload_flag;
	sigaction(SIGCMD_RELOAD, &sa, NULL);
#else	/* WIN32 */
	pipe_create(UPSMON_PIPE_NAME);
#endif	/* WIN32 */
}

/* remember the last time the ups was not critical (OB + LB) */
static void update_crittimer(utype_t *ups)
{
	/* if !OB, !LB, or maybe any of those but also CAL,
	 * then it's not critical, so log the time */
	if ( (!flag_isset(ups->status, ST_ONBATT))
	 ||  (!flag_isset(ups->status, ST_LOWBATT))
	 ||  (flag_isset(ups->status, ST_CAL))
	) {
		time(&ups->lastnoncrit);
		return;
	}

	/* fallthrough: let the timer age */
}

/* handle connecting to upsd, plus get SSL going too if possible */
static int try_connect(utype_t *ups)
{
	int	flags = 0, ret, forcessl = 0, certverify = 0;
	char str_port[16], *certpath = NULL;

	upscli_authconf_t *ac = upscli_get_authconf_item(NULL, ups->hostname,
		snprintf(str_port, sizeof(str_port), "%" PRIu16, ups->port) > 0 ? str_port : NULL, 1);
	upsdebugx(3, "%s: %s authconf entry for UPS [%s] at [%s:%s]",
		__func__, ac ? "Found" : "No", ups->sys, ups->hostname, str_port);

	upsdebugx(1, "%s: Trying to connect to UPS [%s]", __func__, ups->sys);

	clearflag(&ups->status, ST_CLICONNECTED);

	/* force it if configured that way, just try it otherwise */
	if (ac) {
		forcessl = ac->forcessl;
		certverify = ac->certverify;
		certpath = ac->certpath;
	}

	if (forcessl == 1)
		flags |= UPSCLI_CONN_REQSSL;
	else
		flags |= UPSCLI_CONN_TRYSSL;

	if (opt_af == AF_INET)
		flags |= UPSCLI_CONN_INET;

	if (opt_af == AF_INET6)
		flags |= UPSCLI_CONN_INET6;

	if (!certpath) {
		if (certverify == 1) {
			upslogx(LOG_ERR, "Configuration error: "
				"CERTVERIFY is set, but CERTPATH isn't");
			upslogx(LOG_ERR, "UPS [%s]: Connection impossible, "
				"dropping link", ups->sys);

			ups_is_gone(ups);
			drop_connection(ups);

			return 0;	/* failed */
		}
	}

	if (certverify == 1) {
		flags |= UPSCLI_CONN_CERTVERIF;
	}

	ret = upscli_connect(&ups->conn, ups->hostname, ups->port, flags);

	if (ret < 0) {
		upslogx(LOG_ERR, "UPS [%s]: connect failed: %s",
			ups->sys, upscli_strerror(&ups->conn));
		ups_is_gone(ups);
		return 0;
	}
	upsdebugx(3, "%s: UPS [%s]: connect succeeded",
		__func__, ups->sys);

	/* we're definitely connected now */
	setflag(&ups->status, ST_CLICONNECTED);

	/* prevent connection leaking to NOTIFYCMD */
	set_close_on_exec(upscli_fd(&ups->conn));

	/* now try to authenticate to upsd */

	ret = do_upsd_auth(ups);

	if (ret == 1)
		return 1;		/* everything is happy */

	/* something failed in the auth so we may not be completely logged in */

	/* FUTURE: do something beyond the error msgs from do_upsd_auth? */

	return 0;
}

/* deal with the contents of STATUS or ups.status for this ups */
static void parse_status(utype_t *ups, char *status, char *buzzword, char *buzzwordX)
{
	char	*statword, *ptr, other_stat_words[SMALLBUF];
	int	handled_stat_words = 0, changed_other_stat_words = 0,
		is_eco_buzzword = 0;
	st_tree_timespec_t	st_start;

	clear_alarm();

	upsdebugx(2, "%s: [%s]", __func__, status);

	/* empty response is the same as a dead ups */
	if (status == NULL || status[0] == '\0') {
		ups_is_gone(ups);
		return;
	}

	ups_is_alive(ups);

	/* clear these out early if they disappear */
	if (!strstr(status, "LB"))
		clearflag(&ups->status, ST_LOWBATT);
	if (!strstr(status, "FSD")) {
		clearflag(&ups->status, ST_FSD);
		ups->lastfsdnotify = 0;
	}

	/* similar to above - clear these flags and send notifications */
	if (!strstr(status, "CAL"))
		ups_is_notcal(ups);
	if (!strstr(status, "OFF"))
		ups_is_notoff(ups);
	if (!strstr(status, "BYPASS"))
		ups_is_notbypass(ups);
	if (!strstr(status, "ALARM"))
		ups_is_notalarm(ups);
	if (!strstr(status, "OVER"))
		ups_is_notover(ups);
	if (!strstr(status, "TRIM"))
		ups_is_nottrim(ups);
	if (!strstr(status, "BOOST"))
		ups_is_notboost(ups);

	/* NOTE: ECO Should not be happening as a status or alarm anymore
	 * but we may still notify about changes in the ups.mode.buzzword */
	if (buzzword && *buzzword && (
		   !strstr(buzzword, ":ECO")
		|| !strstr(buzzword, ":ESS")
		|| !strstr(buzzword, ":HE")
		|| !strstr(buzzword, ":SMART")
	)) {
		is_eco_buzzword = 1;
	} else
	if (buzzwordX && *buzzwordX && (
		   !strstr(buzzwordX, ":ECO")
		|| !strstr(buzzwordX, ":ESS")
		|| !strstr(buzzwordX, ":HE")
		|| !strstr(buzzwordX, ":SMART")
	)) {
		is_eco_buzzword = 1;
	}

	if (!strstr(status, "ECO") && !is_eco_buzzword) {
		ups_is_noteco(ups);
	} else if (is_eco_buzzword) {
		ups_is_eco(ups);
	}

	statword = status;
	/* Track what status tokens we no longer see */
	state_get_timestamp(&st_start);
	other_stat_words[0] = '\0';

	/* split up the status words and parse each one separately */
	while (statword != NULL) {
		int	handled = 0;

		ptr = strchr(statword, ' ');
		if (ptr)
			*ptr++ = '\0';

		upsdebugx(3, "parsing: [%s]", statword);
		handled_stat_words++;

		/* Keep in sync with "Status data" chapter of docs/new-drivers.txt */
		if (!strcasecmp(statword, "OL")) {
			ups_on_line(ups);
			handled++;
		}
		else if (!strcasecmp(statword, "OB")) {
			ups_on_batt(ups);
			handled++;
		}
		else if (!strcasecmp(statword, "LB")) {
			ups_low_batt(ups);
			handled++;
		}
		else if (!strcasecmp(statword, "RB")) {
			upsreplbatt(ups);
			handled++;
		}
		else if (!strcasecmp(statword, "CAL")) {
			ups_is_cal(ups);
			handled++;
		}
		else if (!strcasecmp(statword, "OFF")) {
			ups_is_off(ups);
			handled++;
		}
		else if (!strcasecmp(statword, "BYPASS")) {
			ups_is_bypass(ups);
			handled++;
		}
		else if (!strcasecmp(statword, "ECO")) {
			/* NOTE: ECO Should not be happening
			 * as a status or alarm anymore */
			ups_is_eco(ups);
			handled++;
		}
		else if (!strcasecmp(statword, "ALARM")) {
			ups_is_alarm(ups);
			handled++;
		}
		else if (!strcasecmp(statword, "OVER")) {
			ups_is_over(ups);
			handled++;
		}
		else if (!strcasecmp(statword, "TRIM")) {
			ups_is_trim(ups);
			handled++;
		}
		else if (!strcasecmp(statword, "BOOST")) {
			ups_is_boost(ups);
			handled++;
		}
		/* do it last to override any possible OL */
		else if (!strcasecmp(statword, "FSD")) {
			ups_fsd(ups);
			handled++;
		}
		/* Known standard status tokens, some being obsoleted, no upsmon reaction assigned */
		else if (
		    !strcasecmp(statword, "HB")
		 || !strcasecmp(statword, "CHRG")
		 || !strcasecmp(statword, "DISCHRG")
		 || !strcasecmp(statword, "OVER")
		 || !strcasecmp(statword, "TRIM")
		 || !strcasecmp(statword, "BOOST")
		) {
			/* FIXME: Do we want these logged similar to OTHERs? */
			upsdebugx(4, "Known and ignored status token: [%s]", statword);
			handled++;
		}

		if (!handled) {
			/* NOTE: Could just state_getinfo() but then
			 *  to refresh the timestamp we'd need to walk
			 *  it again. So replicating a bit of that code. */
			st_tree_t	*sttmp = (ups->status_tokens ? state_tree_find(ups->status_tokens, statword) : NULL);

			/* Driver reported something non-standard? */
			upsdebugx(4, "Unexpected status token: [%s]", statword);

			snprintfcat(other_stat_words,
				sizeof(other_stat_words), "%s%s",
				*other_stat_words ? " " : "",
				statword);

			/* Part of our job is to update the timestamp,
			 * so we can report which tokens disappeared
			 * and eject them from the list.
			 *
			 * The recorded value currently does not matter.
			 *
			 * FIXME: Use the value as e.g. "0"/"1" and
			 *  maybe the state->aux as counter, to track
			 *  and report that the non-standard token
			 *  was seen more than once?
			 */
			if (sttmp) {
				/* Start from the discovered node to shortcut to
				 * (static) st_tree_node_refresh_timestamp(sttmp)
				 * and complete the info-setting quickly.
				 */
				state_setinfo(&sttmp, statword, "1");
			} else {
				/* This token was not seen last time => new state
				 * Handle with a notification type "OTHER"
				 * to report the new un-handled status. */
				changed_other_stat_words++;
				upsdebugx(5, "Unexpected status token: [%s]: appeared", statword);
				state_setinfo(&(ups->status_tokens), statword, "1");
			}
		}

		update_crittimer(ups);

		statword = ptr;
	}

	if (ups->status_tokens) {
		st_tree_t	*node = ups->status_tokens, *sttmp = node;

		/* Scroll to the leftmost entry for alphanumeric sorted processing */
		while (sttmp) {
			node = sttmp;
			sttmp = sttmp->left;
		}

		/* Go from left to right, on a freeing spree if need be */
		while (node) {
			sttmp = node->right;
			if (st_tree_node_compare_timestamp(node, &st_start) < 0) {
				upsdebugx(5, "Unexpected status token: [%s]: disappeared",
					NUT_STRARG(node->var));
				changed_other_stat_words++;

				/* whatever is on the left, hang it off current right */
				if (node->right) {
					node->right->left = node->left;	/* May be NULL*/
				}
				/* whatever is on the right, hang it off current left */
				if (node->left) {
					node->left->right = node->right;	/* May be NULL*/
				}

				if (node == ups->status_tokens) {
					ups->status_tokens = node->left ? node->left : node->right;
				}

				/* forget the neighbors before dropping the remaining
				 * "tree" of one node */
				node->right = NULL;
				node->left = NULL;

				state_infofree(node);
			}
			node = sttmp;
		}
	}

	if (changed_other_stat_words) {
		if (*other_stat_words) {
			do_notify(ups, NOTIFY_OTHER, other_stat_words);
		} else {
			do_notify(ups, NOTIFY_NOTOTHER, NULL);

			/* No words remain, drop the tree if still there */
			if (ups->status_tokens) {
				state_infofree(ups->status_tokens);
				ups->status_tokens = NULL;
			}
		}
	}

	upsdebugx(3, "Handled %d status tokens", handled_stat_words);
}

/* see what the status of the UPS is and handle any changes */
static void pollups(utype_t *ups)
{
	char	status[SMALLBUF], buzzmode[SMALLBUF], buzzmodeX[SMALLBUF];
	int	pollfail_log = 0;	/* if we throttle, only upsdebugx() but not upslogx() the failures */
	int	upserror, got_status, got_buzzmode, got_buzzmodeX;

	/* try a reconnect here */
	if (!flag_isset(ups->status, ST_CLICONNECTED)) {
		if (try_connect(ups) != 1) {
			return;
		}
	}

	if (upscli_ssl(&ups->conn) == 1)
		upsdebugx(2, "%s: %s [SSL]", __func__, ups->sys);
	else
		upsdebugx(2, "%s: %s", __func__, ups->sys);

	set_alarm();

	if ((got_status = get_var(ups, "status", status, sizeof(status))))
		status[0] = '\0';
	if ((got_buzzmode = get_var(ups, "buzzword", buzzmode, sizeof(buzzmode))))
		buzzmode[0] = '\0';
	if ((got_buzzmodeX = get_var(ups, "X-buzzword", buzzmodeX, sizeof(buzzmodeX))))
		buzzmodeX[0] = '\0';

	if (got_status == 0 || got_buzzmode == 0 || got_buzzmodeX == 0) {
		clear_alarm();

		/* reset pollfail log throttling */
#if 0
		/* Note: last error is never cleared, so we reset it below */
		upserror = upscli_upserror(&ups->conn);
		upsdebugx(3, "%s: Poll UPS [%s] after getvar(status) okay: upserror=%d: %s",
			__func__, ups->sys, upserror, upscli_strerror(&ups->conn));
#endif
		upserror = UPSCLI_ERR_NONE;
		if (pollfail_log_throttle_max >= 0
		&&  ups->pollfail_log_throttle_state != upserror
		) {
			/* Notify throttled log that we are okay now */
			upslogx(LOG_ERR, "Poll UPS [%s] recovered from "
				"failure state code %d - now %d",
				ups->sys, ups->pollfail_log_throttle_state,
				upserror);
		}
		ups->pollfail_log_throttle_state = upserror;
		ups->pollfail_log_throttle_count = -1;

		parse_status(ups, status, buzzmode, buzzmodeX);
		return;
	}

	/* fallthrough: no communications */
	clear_alarm();

	/* try to make some of these a little friendlier */
	upserror = upscli_upserror(&ups->conn);
	upsdebugx(3, "%s: Poll UPS [%s] after getvar(status) failed: upserror=%d",
		__func__, ups->sys, upserror);
	if (pollfail_log_throttle_max < 0) {
		/* Log properly on each loop */
		pollfail_log = 1;
	} else {
		if (ups->pollfail_log_throttle_state == upserror) {
			/* known issue, no syslog spam now... maybe */
			if (pollfail_log_throttle_max == 0) {
				/* Only log once for start or end of the same
				 * failure state */
				pollfail_log = 0;
			} else {
				/* here (pollfail_log_throttle_max > 0) :
				 * only log once for start, every MAX iterations,
				 * and end of the same failure state
				 */
				if (ups->pollfail_log_throttle_count++ >= (pollfail_log_throttle_max - 1)) {
					/* ping... */
					pollfail_log = 1;
					ups->pollfail_log_throttle_count = 0;
				} else {
					pollfail_log = 0;
				}
			}
		} else {
			/* new error => reset pollfail log throttling and log it
			 * now (numeric states here, string for new state below) */
			if (pollfail_log_throttle_max == 0) {
				upslogx(LOG_ERR, "Poll UPS [%s] failure state code "
					"changed from %d to %d; "
					"report below will not be repeated to syslog:",
					ups->sys, ups->pollfail_log_throttle_state,
					upserror);
			} else {
				upslogx(LOG_ERR, "Poll UPS [%s] failure state code "
					"changed from %d to %d; "
					"report below will only be repeated to syslog "
					"every %d polling loop cycles (%u sec):",
					ups->sys, ups->pollfail_log_throttle_state,
					upserror, pollfail_log_throttle_max,
					pollfail_log_throttle_max * pollfreq);
			}

			ups->pollfail_log_throttle_state = upserror;
			ups->pollfail_log_throttle_count = 0;
			pollfail_log = 1;
		}
	}

	switch (upserror) {
		case UPSCLI_ERR_UNKNOWNUPS:
			if (pollfail_log) {
				upslogx(LOG_ERR, "Poll UPS [%s] failed - [%s] "
					"does not exist on server %s",
					ups->sys, ups->upsname,	ups->hostname);
			} else {
				upsdebugx(1, "Poll UPS [%s] failed - [%s] "
					"does not exist on server %s",
					ups->sys, ups->upsname,	ups->hostname);
			}
			break;

		default:
			if (pollfail_log) {
				upslogx(LOG_ERR, "Poll UPS [%s] failed - %s",
					ups->sys, upscli_strerror(&ups->conn));
			} else {
				upsdebugx(1, "Poll UPS [%s] failed - [%s]",
					ups->sys, upscli_strerror(&ups->conn));
			}
			break;
	}

	/* throw COMMBAD or NOCOMM as conditions may warrant */
	ups_is_gone(ups);

	/* if upsclient lost the connection, clean up things on our side */
	if (upscli_fd(&ups->conn) == -1) {
		drop_connection(ups);
		return;
	}
}

/* see if the powerdownflag file is there and proper */
static int pdflag_status(void)
{
	FILE	*pdf;
	char	buf[SMALLBUF];

	if (!powerdownflag)
		return 0;	/* unusable */

	pdf = fopen(powerdownflag, "r");

	if (pdf == NULL)
		return 0;	/* not there */

	/* if it exists, see if it has the right text in it */

	if (fgets(buf, sizeof(buf), pdf) == NULL) {
		upslog_with_errno(LOG_ERR, "'%s' exists, but we can't read from it", powerdownflag);
	}
	fclose(pdf);

	/* reasoning: say upsmon.conf is world-writable (!) and some nasty
	 * user puts something "important" as the power flag file.  This
	 * keeps upsmon from utterly trashing it when starting up or powering
	 * down at the expense of not shutting down the UPS.
	 *
	 * solution: don't let mere mortals edit that configuration file.
	 */

	if (!strncmp(buf, SDMAGIC, strlen(SDMAGIC)))
		return 1;	/* exists and looks good */

	return -1;	/* error: something else is in there */
}

/* only remove the flag file if it's actually from us */
static void clear_pdflag(void)
{
	int	ret;

	ret = pdflag_status();

	if (ret == -1)  {
		upslogx(LOG_ERR, "POWERDOWNFLAG (%s) does not contain "
			"the upsmon magic string (not a NUT file) - "
			"disabling!", powerdownflag);
		powerdownflag = NULL;
		return;
	}

	/* it's from us, so we can remove it */
	if (ret == 1)
		unlink(powerdownflag);
}

/* exit with success only if the POWERDOWNFLAG file is configured,
 * exists and has proper contents */
static int check_pdflag(void)
{
	int	ret;

	ret = pdflag_status();

	if (ret == -1) {
		upslogx(LOG_ERR, "POWERDOWNFLAG (%s) does not contain "
			"the upsmon magic string", powerdownflag);
		return EXIT_FAILURE;
	}

	if (ret == 0) {
		/* not there - this is not a shutdown event */
		upslogx(LOG_ERR, "Power down flag is not set");
		return EXIT_FAILURE;
	}

	if (ret != 1) {
		upslogx(LOG_ERR, "Programming error: pdflag_status returned %d",
			ret);
		return EXIT_FAILURE;
	}

	/* only thing left - must be time for a shutdown */
	upslogx(LOG_INFO, "Power down flag is set");
	return EXIT_SUCCESS;
}

static void help(const char *arg_progname)
	__attribute__((noreturn));

/* For getopt loops; should match usage documented below: */
static const char	optstring[] = "+DFBhic:P:f:pu:VK46W:";

static void help(const char *arg_progname)
{
	int old_debug_level = nut_debug_level;
	int old_debug_level_args = nut_debug_level_args;
	int old_debug_level_global = nut_debug_level_global;

	/* Try to get POWERDOWNFLAG? */
	if (!powerdownflag) {
		/* Avoid fatalx() on bad/absent configs */
		reload_flag = -1;

		/* Hush messages normally emitted by loadconfig() */
		nut_debug_level = -2;
		nut_debug_level_args = -2;
		nut_debug_level_global = -2;
		upscli_upslog_set_debug_level(nut_debug_level, nut_common_cookie());

		loadconfig();

		nut_debug_level = old_debug_level;
		nut_debug_level_args = old_debug_level_args;
		nut_debug_level_global = old_debug_level_global;
		upscli_upslog_set_debug_level(nut_debug_level, nut_common_cookie());

		/* Separate from logs emitted by loadconfig() */
		/* printf("\n"); */
	}

	print_banner_once(arg_progname, 2);
	printf("NUT client which monitors UPS servers and may initiate shutdown if necessary.\n");

	printf("\nusage: %s [OPTIONS]\n\n", arg_progname);
	printf("  -c <cmd>	send command to running process\n");
	printf("		commands:\n");
	printf("		 - fsd: shutdown all primary-mode UPSes (use with caution)\n");
	printf("		 - reload: reread configuration\n");
	printf("		 - stop: stop monitoring and exit\n");
#ifndef WIN32
	printf("  -P <pid>	send the signal above to specified PID (bypassing PID file)\n");
#endif	/* !WIN32 */
	printf("  -D		raise debugging level (and stay foreground by default)\n");
	printf("  -F		stay foregrounded even if no debugging is enabled\n");
	printf("  -B		stay backgrounded even if debugging is bumped\n");
	printf("  -K		checks POWERDOWNFLAG (%s), sets exit code to 0 if set\n",
		powerdownflag ? powerdownflag : "***NOT CONFIGURED***");
	printf("  -p		always run privileged (disable privileged parent)\n");
	printf("  -u <user>	run child as user <user> (ignored when using -p)\n");
	printf("  -4		IPv4 only\n");
	printf("  -6		IPv6 only\n");
	printf("\nCommon arguments:\n");
	printf("  -V         - display the version of this software\n");
	printf("  -W <secs>  - network timeout for initial connections (default: %s)\n",
		UPSCLI_DEFAULT_CONNECT_TIMEOUT);
	printf("  -h         - display this help text\n");

	nut_report_config_flags();
	upscli_report_build_details();

	printf("\n%s", suggest_doc_links(arg_progname, "upsmon.conf"));

	exit(EXIT_SUCCESS);
}

#ifndef WIN32
static void runparent(int fd)
	__attribute__((noreturn));

static void runparent(int fd)
{
	ssize_t	ret;
	int	sret;
	char	ch;
	time_t	start;

	/* NOTE: This method runs as root in the privileged sub-process;
	 * it is not executed if we do not use_pipe and run as a monolith.
	 */

	/* handling signals is the child's job */
#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_STRICT_PROTOTYPES)
# pragma GCC diagnostic push
# pragma GCC diagnostic ignored "-Wstrict-prototypes"
#endif
	signal(SIGHUP, SIG_IGN);
	signal(SIGUSR1, SIG_IGN);
	signal(SIGUSR2, SIG_IGN);
#if (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_PUSH_POP) && (defined HAVE_PRAGMA_GCC_DIAGNOSTIC_IGNORED_STRICT_PROTOTYPES)
# pragma GCC diagnostic pop
#endif

	/* block indefinitely, until child decides to exit or shut down */
	ret = read(fd, &ch, 1);

	if (ret < 1) {
		if (errno == ENOENT)
			fatalx(EXIT_FAILURE, "upsmon parent: exiting (child exited)");

		fatal_with_errno(EXIT_FAILURE, "upsmon parent: read");
	}

	if (ch != 1)
		fatalx(EXIT_FAILURE, "upsmon parent: got bogus pipe command %c", ch);

	/* If we would handle SHUTDOWNEXIT as a finite delay below,
	 * that time should include the duration of SHUTDOWNCMD too */
	time(&start);

	upsnotify(NOTIFY_STATE_STOPPING, "Parent: calling shutdown command");
	upsnotify_extend_timeout_usec = UPSNOTIFY_EXTEND_TIMEOUT_USEC_INFINITY;
	upsnotify(NOTIFY_STATE_EXTEND_TIMEOUT, NULL);

	/* have to do this here - child is unprivileged */
	set_pdflag();

	upsdebugx(1, "%s: upsmon parent: Calling shutdown command: %s",
		__func__, shutdowncmd_concat);
	sret = system(shutdowncmd_concat);

	if (sret != 0)
		upslogx(LOG_ERR, "upsmon parent: Unable to call shutdown command: %s",
			shutdowncmd_concat);

	if (shutdownexitdelay) {
		/* make sure the child is still alive - inverse of check_parent() */
		int	waitstatus = 0;
		pid_t	waitret;
		time_t	now;

		upsdebugx(1, "upsmon parent (exit_flag=%d): "
			"waiting for child %" PRIiMAX " to exit, "
			"after %s (%i) shutdown command: %s",
			exit_flag, (intmax_t)pid_pipechild,
			(sret == 0 ? "calling" : "trying to call"),
			sret, shutdowncmd_concat);
		upsnotify(NOTIFY_STATE_EXTEND_TIMEOUT, "Parent: waiting for child to exit");

		do {
			waitret = waitpid(pid_pipechild, &waitstatus, WNOHANG);

			upsdebugx(3, "upsmon parent: wait for child returned status=%d, pid=%" PRIiMAX, waitstatus, (intmax_t)waitret);
			if (waitret != 0 && (WIFEXITED(waitstatus) || WIFSIGNALED(waitstatus))) {
				if ( (pid_pipechild > 0 && pid_pipechild == waitret)
				||   (pid_pipechild <= 0)
				) {
					/* If we know specific child PID
					 * to wait for, do so; otherwise
					 * any child suffices (but may be
					 * a "notify" sub-process etc.) */
					/* TOTHINK: Try to write into the
					 *  "pipefd" and check that this
					 *  attempt errors out? */
					upsdebugx(1, "upsmon parent: child has exited");
					break;
				}
			}

			if (shutdownexitdelay > 0) {
				time(&now);
				if (difftime(now, start) > shutdownexitdelay) {
					upsdebugx(1, "upsmon parent: SHUTDOWNEXIT timeout expired");
					break;
				}
			}

			sleep(1);
		} while(!exit_flag);
		upsdebugx(1, "upsmon parent: exit_flag=%d", exit_flag);
	}

	close(fd);
	upslogx(LOG_WARNING, "upsmon parent: Exiting after %s (%i) shutdown command: %s",
		(sret == 0 ? "calling" : "trying to call"),
		sret, shutdowncmd_concat);
	exit(EXIT_SUCCESS);
}
#endif	/* !WIN32 */

/* fire up the split parent/child scheme */
static void start_pipe(void)
{
#ifndef WIN32
	int	ret;
	pid_t	pid;

	ret = pipe(pipefd);

	if (ret)
		fatal_with_errno(EXIT_FAILURE, "pipe creation failed");

	pid = fork();

	if (pid < 0)
		fatal_with_errno(EXIT_FAILURE, "fork failed");

	/* start the privileged parent */
	if (pid != 0) {
		close(pipefd[1]);
		setproctag("priv-parent");
		pid_pipechild = pid;
		upsdebugx(1, "%s (parent): forked a child (%" PRIiMAX ") to run the main loop", __func__, (intmax_t)pid);
		runparent(pipefd[0]);

#ifndef HAVE___ATTRIBUTE__NORETURN
		exit(EXIT_FAILURE);	/* NOTREACHED */
#endif
	}

	close(pipefd[0]);
	setproctag("main-loop");
	upsdebugx(1, "%s (child): forked a child to run the main loop", __func__);

	/* prevent pipe leaking to NOTIFYCMD */
	set_close_on_exec(pipefd[1]);
#endif	/* !WIN32 */
	/* NOTE: Not applicable to WIN32 - no parent/child split */
}

static void delete_ups(utype_t *target)
{
	utype_t	*ptr, *last;

	if (!target)
		return;

	ptr = last = firstups;

	while (ptr) {
		if (ptr == target) {
			upslogx(LOG_NOTICE, "No longer monitoring UPS [%s]",
				target->sys);

			/* disconnect cleanly */
			drop_connection(ptr);

			/* about to delete the first ups? */
			if (ptr == last)
				firstups = (utype_t *)ptr->next;
			else
				last->next = ptr->next;

			/* release memory */

			ups_free(ptr);

			return;
		}

		last = ptr;
		ptr = (utype_t *)ptr->next;
	}

	/* shouldn't happen */
	upslogx(LOG_ERR, "delete_ups: UPS not found");
}

/* see if we can open a file */
static int check_file(const char *fn)
{
	FILE	*f;

	f = fopen(fn, "r");

	if (!f) {
		upslog_with_errno(LOG_ERR, "Reload failed: can't open %s", fn);
		return 0;	/* failed */
	}

	fclose(f);
	return 1;	/* OK */
}

static void reload_conf(void)
{
	utype_t	*tmp, *next;

	upslogx(LOG_INFO, "Reloading configuration");

	/* sanity check */
	if (!check_file(configfile)) {
		reload_flag = 0;
		return;
	}

	/* flip through ups list, clear retain value */
	tmp = firstups;

	while (tmp) {
		tmp->retain = 0;
		tmp = (utype_t *)tmp->next;
	}

	/* reset paranoia checker */
	totalpv = 0;

	/* reread upsmon.conf */
	loadconfig();

	/* go through the utype_t struct again */
	tmp = firstups;
	while (tmp) {
		next = (utype_t *)tmp->next;

		/* !retain means it wasn't in the .conf this time around */
		if (tmp->retain == 0)
			delete_ups(tmp);

		tmp = next;
	}

	/* see if the user just blew off a foot */
	if (totalpv < minsupplies) {
		upslogx(LOG_CRIT, "Fatal error: total power value (%u) less "
			"than MINSUPPLIES (%u)", totalpv, minsupplies);

		fatalx(EXIT_FAILURE, "Impossible power configuration, unable to continue");
	}

	/* finally clear the flag */
	reload_flag = 0;
}

/* make sure the parent is still alive */
static void check_parent(void)
{
	int	ret;
	fd_set	rfds;
	struct	timeval	tv;
	time_t	now;
	static	time_t	lastwarn = 0;

	FD_ZERO(&rfds);
	FD_SET(pipefd[1], &rfds);

	tv.tv_sec = 0;
	tv.tv_usec = 0;

	ret = select(pipefd[1] + 1, &rfds, NULL, NULL, &tv);

	if (ret == 0)
		return;

	/* this should never happen, but we MUST KNOW if it ever does */

	time(&now);

	/* complain every 2 minutes */
	if ((now - lastwarn) < 120)
		return;

	lastwarn = now;
	do_notify(NULL, NOTIFY_NOPARENT, NULL);

	/* also do this in case the notifier isn't being effective */
	upslogx(LOG_ALERT, "Parent died - shutdown impossible");
}

static void init_Inhibitor(const char *prog)
{
	static int	sleep_inhibitor_fail_reported = 0;
	static int	sleep_status_ability_reported = 0;

	if (INVALID_FD(sleep_inhibitor_fd)) {
		/* See https://www.freedesktop.org/software/systemd/man/latest/org.freedesktop.login1.html
		 * and https://systemd.io/INHIBITOR_LOCKS/ documentation about option values.
		 */
		sleep_inhibitor_fd = Inhibit("sleep", prog, "Careful handling of OS sleep with regard to power device monitoring", "delay");
		if (VALID_FD(sleep_inhibitor_fd)) {
			upslogx(LOG_INFO, "%s: initialized OS integration for sleep inhibitor", prog);
			sleep_inhibitor_fail_reported = 0;
		} else {
			if (!sleep_inhibitor_fail_reported) {
				upslogx(LOG_WARNING, "%s: failed to initialize OS integration for sleep inhibitor", prog);
			}
			sleep_inhibitor_fail_reported = 1;
		}

		if (!sleep_status_ability_reported && isPreparingForSleepSupported()) {
			/* At this point isSupported may be -1 (unknown yet),
			 * make a query to be sure */
			sleep_inhibitor_status = isPreparingForSleep();
			if (isPreparingForSleepSupported()) {
				upslogx(LOG_INFO, "%s: initialized OS integration for sleep/wake monitoring", prog);
			} else {
				upslogx(LOG_INFO, "%s: failed to initialize OS integration for sleep/wake monitoring", prog);
			}
			sleep_status_ability_reported = 1;
		}
	}
}

int main(int argc, char *argv[])
{
	/* Make sure all related logs (copies of code that may
	 * be spread in different NUT common libs) start on the
	 * same note; execute this call before everything else,
	 * at the cost of a temporary otherwise useless variable. */
	const struct timeval	*upslog_start_tmp = upscli_upslog_start_sync(upslog_start_sync(NULL), nut_common_cookie());
	const char	*prog = getprogname_argv0_default(argc > 0 ? argv[0] : NULL, "upsmon");
	const char	*net_connect_timeout = NULL;
	int	opt_ret = 0, cmdret = -1, checking_flag = 0, foreground = -1;
	struct timeval	prevstart;

#ifndef WIN32
	pid_t	oldpid = -1;
	int	cmd = 0;
#else	/* WIN32 */
	const char * cmd = NULL;
	DWORD ret;

	HANDLE		handles[MAXIMUM_WAIT_OBJECTS];
	int		maxhandle = 0;
	pipe_conn_t	*conn;
#endif	/* WIN32 */

	NUT_UNUSED_VARIABLE(upslog_start_tmp);
	upscli_upslog_setprocname(xstrdup(getmyprocname()), nut_common_cookie());

	print_banner_once(prog, 0);

	/* if no configuration file is specified on the command line, use default */
	configfile = (char *)xmalloc(SMALLBUF);
	snprintf(configfile, SMALLBUF, "%s/upsmon.conf", confpath());
	configfile = (char *)xrealloc(configfile, strlen(configfile) + 1);

	run_as_user = xstrdup(RUN_AS_USER);

	while ((opt_ret = getopt(argc, argv, optstring)) != -1) {
		switch (opt_ret) {
			case 'c':
				if (!strncmp(optarg, "fsd", strlen(optarg))) {
					cmd = SIGCMD_FSD;
				} else
				if (!strncmp(optarg, "stop", strlen(optarg))) {
					cmd = SIGCMD_STOP;
				} else
				if (!strncmp(optarg, "reload", strlen(optarg))) {
					cmd = SIGCMD_RELOAD;
				}

				/* bad command name given */
				if (cmd == 0)
					help(prog);
				break;
#ifndef WIN32
			case 'P':
				if ((oldpid = parsepid(optarg)) < 0)
					help(prog);
				break;
#endif	/* !WIN32 */
			case 'D':
				nut_debug_level++;
				nut_debug_level_args++;
				upscli_upslog_set_debug_level(nut_debug_level, nut_common_cookie());
				break;
			case 'F':
				foreground = 1;
				break;
			case 'B':
				foreground = 0;
				break;
			case 'f':
				free(configfile);
				configfile = xstrdup(optarg);
				break;
			case 'h':
				help(prog);
#ifndef HAVE___ATTRIBUTE__NORETURN
				break;
#endif
			case 'K':
				checking_flag = 1;
				break;
			case 'p':
				use_pipe = 0;
				break;
			case 'u':
				free(run_as_user);
				run_as_user = xstrdup(optarg);
				break;
			case 'V':
				/* just show the version and optional
				 * CONFIG_FLAGS banner if available */
				print_banner_once(prog, 1);
				nut_report_config_flags();
				exit(EXIT_SUCCESS);
			case '4':
				opt_af = AF_INET;
				break;
			case '6':
				opt_af = AF_INET6;
				break;
			case 'W':
				net_connect_timeout = optarg;
				break;
			default:
				help(prog);
#ifndef HAVE___ATTRIBUTE__NORETURN
				break;
#endif
		}
	}

	if (foreground < 0) {
		if (nut_debug_level > 0) {
			foreground = 1;
		} else {
			foreground = 0;
		}
	}

	{ /* scoping */
		char *s = getenv("NUT_DEBUG_LEVEL");
		int l;
		if (s && str_to_int(s, &l, 10)) {
			if (l > 0 && nut_debug_level_args < 1) {
				upslogx(LOG_INFO, "Defaulting debug verbosity to NUT_DEBUG_LEVEL=%d "
					"since none was requested by command-line options", l);
				nut_debug_level = l;
				nut_debug_level_args = l;
			}	/* else follow -D settings */
		}	/* else nothing to bother about */
		upscli_upslog_set_debug_level(nut_debug_level, nut_common_cookie());
	}

	if (cmd) {
		setproctag("signaler");
	} else {
		setproctag("init");
	}

	if (upscli_init_default_connect_timeout(net_connect_timeout, NULL, UPSCLI_DEFAULT_CONNECT_TIMEOUT) < 0) {
		fatalx(EXIT_FAILURE, "Error: invalid network timeout: %s",
			net_connect_timeout);
	}

	/* Note: "cmd" may be non-trivial to command that instance by
	 * explicit PID number or lookup in PID file (error if absent).
	 * Otherwise, we are being asked to start and "cmd" is 0/NULL -
	 * for probing whether a competing older instance of this program
	 * is running (error if it is).
	 */
	/* Hush the fopen(pidfile) message but let "real errors" be seen */
	nut_sendsignal_debug_level = NUT_SENDSIGNAL_DEBUG_LEVEL_KILL_SIG0PING - 1;
#ifndef WIN32
	/* If cmd == 0 we are starting and check if a previous instance
	 * is running by sending signal '0' (i.e. 'kill <pid> 0' equivalent)
	 */
	if (oldpid < 0) {
		cmdret = sendsignal(prog, cmd, 1);
	} else {
		cmdret = sendsignalpid(oldpid, cmd, prog, 1);
	}

#else	/* WIN32 */
	if (cmd) {
		/* Command the running daemon, it should be there */
		cmdret = sendsignal(UPSMON_PIPE_NAME, cmd, 1);
	} else {
		/* Starting new daemon, check for competition */
		mutex = CreateMutex(NULL, TRUE, UPSMON_PIPE_NAME);
		if (mutex == NULL) {
			if (GetLastError() != ERROR_ACCESS_DENIED) {
				fatalx(EXIT_FAILURE,
					"Can not create mutex %s : %d.\n",
					UPSMON_PIPE_NAME, (int)GetLastError());
			}
		}

		cmdret = -1; /* unknown, maybe ok */
		if (GetLastError() == ERROR_ALREADY_EXISTS
		||  GetLastError() == ERROR_ACCESS_DENIED
		) {
			cmdret = 0; /* known conflict */
		}
	}
#endif	/* WIN32 */

	switch (cmdret) {
	case 0:
		if (cmd) {
			upsdebugx(1, "Signaled old daemon OK");
		} else {
			if (checking_flag) {
				printf("Note: A previous upsmon instance is already running!\n");
				printf("Usually it should not be running during OS shutdown,\n");
				printf("which is when checking POWERDOWNFLAG makes most sense.\n");
			} else {
				printf("Fatal error: A previous upsmon instance is already running!\n");
				printf("Either stop the previous instance first, or use the 'reload' command.\n");
				exit(EXIT_FAILURE);
			}
		}
		break;

	case -3:
	case -2:
		/* if starting new daemon, no competition running -
		 *    maybe OK (or failed to detect it => problem)
		 * if signaling old daemon - certainly have a problem
		 */
		upslogx(LOG_WARNING, "Could not %s PID file "
			"to see if previous upsmon instance is "
			"already running or not!%s",
			(cmdret == -3 ? "find" : "parse"),
			(checking_flag ? " This is okay during OS shutdown, which is when checking POWERDOWNFLAG makes most sense." : ""));
		break;

	case -1:
	case 1:	/* WIN32 */
	default:
		/* if cmd was nontrivial - speak up below, else be quiet */
		upsdebugx(1, "Just failed to send signal, no daemon was running");
		break;
	}

	if (cmd) {
		/* We were signalling a daemon, successfully or not - exit now... */
		if (cmdret != 0) {
			/* sendsignal*() above might have logged more details
			 * for troubleshooting, e.g. about lack of PID file
			 */
			upslogx(LOG_NOTICE, "Failed to signal the currently running daemon (if any)");
#ifndef WIN32
# ifdef HAVE_SYSTEMD
			switch (cmd) {
			case SIGCMD_RELOAD:
				upslogx(LOG_NOTICE, "Try 'systemctl reload %s'%s",
					SERVICE_UNIT_NAME,
					(oldpid < 0 ? " or add '-P $PID' argument" : ""));
				break;
			case SIGCMD_STOP:
				upslogx(LOG_NOTICE, "Try 'systemctl stop %s'%s",
					SERVICE_UNIT_NAME,
					(oldpid < 0 ? " or add '-P $PID' argument" : ""));
				break;
			case SIGCMD_FSD:
				if (oldpid < 0) {
					upslogx(LOG_NOTICE, "Try to add '-P $PID' argument");
				}
				break;
			default:
				upslogx(LOG_NOTICE, "Try 'systemctl <command> %s'%s",
					SERVICE_UNIT_NAME,
					(oldpid < 0 ? " or add '-P $PID' argument" : ""));
				break;
			}
# else	/* not HAVE_SYSTEMD */
			if (oldpid < 0) {
				upslogx(LOG_NOTICE, "Try to add '-P $PID' argument");
			}
# endif	/* not HAVE_SYSTEMD */
#endif	/* not WIN32 */
		}

		upslogx(LOG_WARNING, "Exiting upsmon instance after sending "
			"a signal to the running daemon %ssuccessfully",
			(cmdret == 0 ? "" : "un"));
		exit((cmdret == 0) ? EXIT_SUCCESS : EXIT_FAILURE);
	}

	/* Restore the signal errors verbosity */
	nut_sendsignal_debug_level = NUT_SENDSIGNAL_DEBUG_LEVEL_DEFAULT;

	argc -= optind;
	argv += optind;

	open_syslog(prog);

	if (checking_flag) {
		/* Do not normally report the UPSes we would monitor, etc.
		 * from loadconfig() for just checking the killpower flag */
		if (nut_debug_level == 0) {
			nut_debug_level = -2;
			upscli_upslog_set_debug_level(nut_debug_level, nut_common_cookie());
		}
	}

	/* Make sure default entry is created even if we did not see any
	 * CERT* or AUTHCONF lines yet */
	ac_default = upscli_get_authconf_item(NULL, NULL, NULL, 1);
	upsdebugx(7, "%s: ac_default=%p", __func__, (void*)ac_default);
	if (!ac_default)
		fatalx(EXIT_FAILURE, "Fatal error: unable to get default authconf entry");
	free(ac_default->section);
	ac_default->section = NULL;	/* no section name for default entry */
	upsdebugx(1, "Empty default authconf section created");
	if (nut_debug_level > 4) {
		upscli_dump_authconf_list(NULL, 1, 1);
	}

	loadconfig();

	/* CLI debug level can not be smaller than debug_min specified
	 * in upsmon.conf. Note that non-zero debug_min does not impact
	 * foreground running mode.
	 */
	if (nut_debug_level_global > nut_debug_level) {
		nut_debug_level = nut_debug_level_global;
		upscli_upslog_set_debug_level(nut_debug_level, nut_common_cookie());
	}
	upsdebugx(1, "debug level is '%d'", nut_debug_level);

	if (nut_debug_level > 4) {
		upsdebugx(5, "Collected AUTHCONF entries:");
		upscli_dump_authconf_list(NULL, 0, 0);
	}

	if (checking_flag)
		exit(check_pdflag());

	if (shutdowncmd_argc == 0) {
		printf("Warning: no shutdown command defined%s\n",
			(minsupplies < 1)
			? ", but that is OK for a monitoring-only client."
			: "!");
		fflush(stdout);
	} else {
		/* NOTE: shutdowncmd_concat is constructed without built-in quotes for reporting */
		upsdebugx(1, "will use a shutdown command (SHUTDOWNCMD): '%s'",
			NUT_STRARG(shutdowncmd_concat));
	}

	if (notifycmd_argc == 0) {
		printf("Warning: no custom notification command defined, just so you know\n");
		fflush(stdout);
	} else {
		/* NOTE: notifycmd_concat is constructed with built-in quotes for reporting */
		upsdebugx(1, "will use custom notification command (NOTIFYCMD): %s",
			NUT_STRARG(notifycmd_concat));
	}

	/* we may need to get rid of a flag from a previous shutdown */
	if (powerdownflag != NULL)
		clear_pdflag();
	/* FIXME (else): POWERDOWNFLAG is not defined!!
	 * => fallback to a default value */

	if (totalpv < minsupplies) {
		printf("\nFatal error: insufficient power configured!\n\n");

		printf("Sum of power values........: %u\n", totalpv);
		printf("Minimum value (MINSUPPLIES): %u\n", minsupplies);

		printf("\nEdit your upsmon.conf and change the values.\n");
		exit(EXIT_FAILURE);
	}

	if (!foreground) {
		background();
	}

	/* only do the pipe stuff if the user hasn't disabled it */
	if (use_pipe) {
		struct passwd	*new_uid = get_user_pwent(run_as_user);

		/* === root parent and unprivileged child split here === */
		start_pipe();

		/* we are upsmon-child from this point on
		 * write the pid file now, as we will soon lose root */
		writepid(prog);

		become_user(new_uid);
	} else {
		setproctag("mono");
#ifndef WIN32
		/* Note: upsmon does not fork in WIN32 */
		upslogx(LOG_INFO, "Warning: running as one big root process by request (upsmon -p)");
#endif	/* !WIN32 */

		writepid(prog);
	}

	/* prep our signal handlers */
	setup_signals();

	/* reopen the log for the child process */
	closelog();
	open_syslog(prog);

	upsnotify(NOTIFY_STATE_READY_WITH_PID, NULL);
	gettimeofday(&prevstart, NULL);

	while (exit_flag == 0) {
		utype_t	*ups;
		time_t	ttNow;
		struct timeval	start, end, now;
#ifndef WIN32
		struct timeval	prev;
#endif	/* !WIN32 */
		double	dt = 0;
		int	sleep_overhead_tolerance = 5;

		if (isInhibitSupported())
			init_Inhibitor(prog);

		upsnotify(NOTIFY_STATE_WATCHDOG, NULL);

		/* check flags from signal handlers */
		if (userfsd) {
			upslogx(LOG_WARNING, "Got an FSD signal, initiating forced shutdown");
			forceshutdown();
		}

		if (reload_flag) {
			upsnotify(NOTIFY_STATE_RELOADING, NULL);
			reload_conf();
			upsnotify(NOTIFY_STATE_READY, NULL);
		}

		if (isPreparingForSleepSupported()) {
			if (sleep_inhibitor_status < 0) {
				/* We may be coming fresh from an aborted loop cycle
				 * with *its* finding of pending or finished OS sleep;
				 * do not lose that knowledge by just reading "same as
				 * before" (-1) with another query here! */
				sleep_inhibitor_status = isPreparingForSleep();
			} else if (!isInhibitSupported()) {
				/* We can monitor OS sleep/wake changes, but could not
				 * get an inhibition lock to sync this behavior nicely
				 * (e.g. due to lacking permissions to get such lock).
				 * Our information may be obsolete (e.g. we saw the
				 * beginning of OS sleep, but by the time we got
				 * to this line - we have already woken up) */
				int	new_sleep_inhibitor_status = isPreparingForSleep();
				if (new_sleep_inhibitor_status >= 0 && sleep_inhibitor_status != new_sleep_inhibitor_status) {
					upsdebugx(2, "We had previously learned sleep_inhibitor_status=%d "
						"in a hastily aborted older loop cycle, but by the time "
						"we got to handle it - the current value is %d",
						sleep_inhibitor_status, new_sleep_inhibitor_status);
					sleep_inhibitor_status = new_sleep_inhibitor_status;
				}
			}
			upsdebugx(5, "sleep_inhibitor_status=%d", sleep_inhibitor_status);
		}
		if (sleep_inhibitor_status == 1) {
			/* Preparing for sleep */
			do_notify(NULL, NOTIFY_SUSPEND_STARTING, NULL);
			wake_expected = 1;
			upslogx(LOG_INFO, "%s: Processing OS going to sleep", prog);
			Uninhibit(&sleep_inhibitor_fd);

			upsnotify(NOTIFY_STATE_RELOADING, NULL);
			upsdebugx(0, "%s: Dozing off until system tells us otherwise; send a SIGHUP or SIGTERM to break the loop manually", prog);

			while ((sleep_inhibitor_status = isPreparingForSleep()) == -1 && !reload_flag && !exit_flag) {
				usleep(1000000);
			}

			if (nut_debug_level == 0) {
				upsdebugx(0, "%s: Dozing off finished", prog);
			} else {
				upsdebugx(0, "%s: Dozing off finished: sleep_inhibitor_status=%d reload_flag=%d exit_flag=%d",
					prog, sleep_inhibitor_status, reload_flag, exit_flag);
			}

			/*... when sleep_inhibitor_status has changed (to 0 after waking up?),
			 * go to switch/case below. Or after a user signal, skip on... */
			upsnotify(NOTIFY_STATE_READY, NULL);
			upsnotify(NOTIFY_STATE_WATCHDOG, NULL);

			if (exit_flag) {
				upslogx(LOG_WARNING, "%s: OS was last known to be preparing for sleep, and we have the exit_flag raised now", prog);
				break;
			}

			if (reload_flag && sleep_inhibitor_status != 0) {
				upslogx(LOG_WARNING, "%s: OS was last known to be preparing for sleep, and we were "
					"interrupted by a reload signal. If the sleep does happen later, the system might "
					"shut down after wake-up if UPS info is stale after a known critical power state!",
					prog);
				upsnotify(NOTIFY_STATE_RELOADING, NULL);
				reload_conf();
				upsnotify(NOTIFY_STATE_READY, NULL);
			}
			upsdebugx(5, "sleep_inhibitor_status=%d (after dozing off)", sleep_inhibitor_status);
		}	/*... else go to switch/case below */

		switch (sleep_inhibitor_status) {
			case 0:	/* Waking up */
				/* Note the system clock may be or not be updated */
				gettimeofday(&now, NULL);
				time(&ttNow);
				dt = difftimeval(now, prevstart);

				/* If we had no prior NOTIFY_SUSPEND_STARTING and instead
				 * inferred a wake-up due to a time jump, avoid reporting
				 * SUSPEND_FINISHED which implies an expected sleep.
				 */
				if (unexpected_timejump) {
					if (unexpected_timejump_msg[0] != '\0') {
						/* Delay-loop detected jump (no earlier notify) */
						do_notify(NULL, NOTIFY_SUSPEND_TIMEJUMP_UNEXPECTED, unexpected_timejump_msg);
					}
					/* Otherwise, the general-purpose handler already notified */
				} else if (wake_expected) {
					do_notify(NULL, NOTIFY_SUSPEND_FINISHED, NULL);
				}
				/* Clear flags regardless */
				wake_expected = 0;
				unexpected_timejump = 0;
				unexpected_timejump_msg[0] = '\0';
				upslogx(LOG_INFO, "%s: Processing OS wake-up after sleep; %.06f seconds since previous loop cycle start", prog, dt);
				upsnotify(NOTIFY_STATE_WATCHDOG, NULL);

				upsnotify(NOTIFY_STATE_RELOADING, NULL);
				init_Inhibitor(prog);

				for (ups = firstups; ups != NULL; ups = (utype_t *)ups->next) {
					ups->status = 0;
					ups->lastpoll = ttNow;
				}

				set_reload_flag(1);
				reload_conf();

				upsnotify(NOTIFY_STATE_READY, NULL);
				upsnotify(NOTIFY_STATE_WATCHDOG, NULL);

				break;

			case  1:	/* Handled above */
			case -1:	/* Same as before */
			case -2:	/* !isPreparingForSleepSupported() */
			default:	/* Odd... */
				break;
		}
		/* Reset the value, regardless of support */
		sleep_inhibitor_status = -2;

		for (ups = firstups; ups != NULL; ups = (utype_t *)ups->next) {
			if (isPreparingForSleepSupported() && (sleep_inhibitor_status = isPreparingForSleep()) >= 0) {
				upsdebugx(2, "Aborting UPS polling sub-loop because OS is preparing for sleep or just woke up");
				goto end_loop_cycle;
			}
			pollups(ups);
		}

		/* the bulk of work: recalculate the online power value and see if things are still OK */
		recalc();

		/* make sure the parent hasn't died */
		if (use_pipe)
			check_parent();

#ifndef WIN32
		/* reap children that have exited */
		waitpid(-1, NULL, WNOHANG);
#endif

		if (userfsd) {
			upsdebugx(1, "main loop: learned of FSD recently, can not sleep now");
			goto end_loop_cycle;
		}

#ifndef WIN32
		gettimeofday(&start, NULL);
		upsdebugx(4, "Beginning %u-sec delay between main loop cycles", sleepval);
		if (isPreparingForSleepSupported()) {
			sleep_inhibitor_status = -2;
			/* talking to sdbus and/or many short sleeps
			 * on congested systems can take time */
			sleep_overhead_tolerance = 15;
			now = start;

			while (sleep_inhibitor_status < 0 && dt < sleepval && !exit_flag) {
				prev = now;
				upsdebugx(7, "delay between main loop cycles: before sleep 1...");
				/* WARNING: This call can take several seconds itself
				 * on some systems, seen e.g. with Ubuntu in WSL after
				 * the PC spent some life-time sleeping */
				sleep(1);
				upsdebugx(7, "delay between main loop cycles: after sleep 1...");
				sleep_inhibitor_status = isPreparingForSleep();
				upsdebugx(7, "delay between main loop cycles: after isPreparingForSleep()...");
				gettimeofday(&now, NULL);
				dt = difftimeval(now, start);
				upsdebugx(7, "start=%" PRIiMAX ".%06" PRIiMAX
					" prev=%" PRIiMAX ".%06" PRIiMAX
					" now=%" PRIiMAX ".%06" PRIiMAX
					" dt=%.06f sleepval=%u sleep_inhibitor_status=%d",
					(intmax_t)start.tv_sec, (intmax_t)start.tv_usec,
					(intmax_t)prev.tv_sec, (intmax_t)prev.tv_usec,
					(intmax_t)now.tv_sec, (intmax_t)now.tv_usec,
					dt, sleepval, sleep_inhibitor_status);
				if (dt > (sleepval + sleep_overhead_tolerance) || difftimeval(now, prev) > sleep_overhead_tolerance) {
					upslogx(LOG_WARNING, "It seems we have slept without warning or the system clock was changed (while in delay between main loop cycles) by %.06f seconds", dt);
					if (sleep_inhibitor_status < 0) {
						sleep_inhibitor_status = 0;	/* behave as woken up */
						unexpected_timejump = 1;
						snprintf(unexpected_timejump_msg, sizeof(unexpected_timejump_msg), "%.06f seconds", dt);
					}
				} else if (dt < 0) {
					upslogx(LOG_WARNING, "It seems the system clock was changed into the past (while in delay between main loop cycles) by %.06f seconds", dt);
					sleep_inhibitor_status = 0;	/* behave as woken up */
					unexpected_timejump = 1;
					snprintf(unexpected_timejump_msg, sizeof(unexpected_timejump_msg), "%.06f seconds", dt);
				}
			}

			if (sleep_inhibitor_status >= 0) {
				gettimeofday(&end, NULL);
				upsdebugx(4, "%u-sec delay between main loop cycles finished, took %.06f",
					sleepval, difftimeval(end, start));
				upsdebugx(2, "Aborting polling delay between main loop cycles because OS is preparing for sleep or just woke up");
				goto end_loop_cycle;
			}

			/* NOTE: if exit_flag was raised in sleep-loop above,
			 * so we aborted it, we end soon after ifdef/endif,
			 * and so not handling here specially */
		} else {
			/* sleep tight (unless interrupted by a signal
			 * and a non-zero exit_flag value) */
			sleep(sleepval);
		}
		gettimeofday(&end, NULL);
		upsdebugx(4, "%u-sec delay between main loop cycles finished, took %.06f",
			sleepval, difftimeval(end, start));
#else	/* WIN32 */
		maxhandle = 0;
		memset(&handles, 0, sizeof(handles));

		/* Wait on the read IO of each connections */
		/* TODO: Windows suspend/hibernate tracking might fit here
		 *  if we add a file handle to watch for... something, and
		 *  so wake up quickly to skip the up-to-sleepval delay.
		 */
		for (conn = pipe_connhead; conn; conn = conn->next) {
			handles[maxhandle] = conn->overlapped.hEvent;
			maxhandle++;
		}
		/* Add the new pipe connected event */
		handles[maxhandle] = pipe_connection_overlapped.hEvent;
		maxhandle++;

		gettimeofday(&start, NULL);
		upsdebugx(4, "Beginning %u-sec delay between main loop cycles", sleepval);
		ret = WaitForMultipleObjects(maxhandle, handles, FALSE, sleepval*1000);
		gettimeofday(&end, NULL);
		upsdebugx(4, "%u-sec delay between main loop cycles finished, took %.06f",
			sleepval, difftimeval(end, start));

		if (ret == WAIT_FAILED) {
			upslogx(LOG_ERR, "%s: Wait between main loop cycles failed", prog);
			exit(EXIT_FAILURE);
		}

		if (ret == WAIT_TIMEOUT) {
			continue;
		}

		/* Retrieve the signaled connection */
		for (conn = pipe_connhead; conn != NULL; conn = conn->next) {
			if (conn->overlapped.hEvent == handles[ret-WAIT_OBJECT_0]) {
				break;
			}
		}
		/* a new pipe connection has been signaled */
		if (handles[ret] == pipe_connection_overlapped.hEvent) {
			pipe_connect();
		}
		/* one of the read event handle has been signaled */
		else {
			if (conn != NULL) {
				if (pipe_ready(conn)) {
					if (!strncmp(conn->buf, SIGCMD_FSD, sizeof(SIGCMD_FSD))) {
						user_fsd(1);
					}

					else if (!strncmp(conn->buf, SIGCMD_RELOAD, sizeof(SIGCMD_RELOAD))) {
						set_reload_flag(1);
					}

					else if (!strncmp(conn->buf, SIGCMD_STOP, sizeof(SIGCMD_STOP))) {
						set_exit_flag(1);
					}

					else {
						upslogx(LOG_ERR, "Unknown signal");
					}

					pipe_disconnect(conn);
				}
			}
		}
#endif	/* WIN32 */

		/* General-purpose handling of time jumps for OSes/run-times
		 * without NUT direct support for suspend/inhibit */
		dt = difftimeval(end, start);
		if (dt > (sleepval + sleep_overhead_tolerance)) {
			char	dtstr[SMALLBUF];
			snprintf(dtstr, sizeof(dtstr), "%.06f seconds", dt);
			upslogx(LOG_WARNING, "It seems we have slept without warning or the system clock was changed by %s", dtstr);
			do_notify(ups, NOTIFY_SUSPEND_TIMEJUMP_UNEXPECTED, dtstr);
			/* Mark for subsequent loop to avoid SUSPEND_FINISHED */
			unexpected_timejump = 1;
			unexpected_timejump_msg[0] = '\0'; /* already notified */
			if (sleep_inhibitor_status < 0)
				sleep_inhibitor_status = 0;	/* behave as woken up */
		} else if (dt < 0) {
			char	dtstr[SMALLBUF];
			snprintf(dtstr, sizeof(dtstr), "%.06f seconds", dt);
			upslogx(LOG_WARNING, "It seems the system clock was changed into the past by %s", dtstr);
			do_notify(ups, NOTIFY_SUSPEND_TIMEJUMP_UNEXPECTED, dtstr);
			/* Mark for subsequent loop to avoid SUSPEND_FINISHED */
			unexpected_timejump = 1;
			unexpected_timejump_msg[0] = '\0'; /* already notified */
			if (sleep_inhibitor_status < 0)
				sleep_inhibitor_status = 0;	/* behave as woken up */
		}

		/* Note that "start" is not initialized in all code paths,
		 * e.g. we can skip out early because of FSD or hibernation.
		 */
		prevstart = start;

end_loop_cycle:
		if (exit_flag < 0 && userfsd)
			exit_flag = 0;

		/* If anyone printed anything, be sure it is output
		 * in a timely manner, not buffered indefinitely: */
		fflush(stdout);
		fflush(stderr);
	}

	upslogx(LOG_INFO, "Signal %d: exiting", exit_flag);
	upsnotify(NOTIFY_STATE_STOPPING, "Signal %d: exiting", exit_flag);
	/* TOTHINK: use atexit() instead, to handle any code path? */
	upsmon_cleanup();

	upsdebugx(1, "Finally exiting due to signal %d", exit_flag);
	exit(EXIT_SUCCESS);
}

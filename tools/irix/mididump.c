/*
 * mididump: print the MIDI that comes in to IRIX, one line a message.
 *
 *   cc -n32 -mips3 -O2 -o mididump mididump.c -lmd
 *   ./mididump -l            the ports there are
 *   ./mididump               every port but the software synth
 *   ./mididump -x Mac        one port, with the bytes in hexadecimal
 *
 *   -l   list the ports and stop
 *   -x   print the bytes as well
 *   -c   print each MIDI clock; without it the tempo, once every four beats
 *   -a   print active sensing too
 *   -n N stop after N lines
 *
 * A serial port becomes a MIDI port with, as root:
 *   /usr/sbin/startmidi -n Mac -d /dev/ttyd2 -p rs232 &
 * Control-C stops it and prints how much came.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <bstring.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/time.h>
#include <dmedia/midi.h>

#define PORTS 16

static MDport port[PORTS];
static char *port_name[PORTS];
static int ports = 0;
static int hex = 0, clocks = 0, sensing = 0;
static long lines = 0, most = 0, messages = 0, clock_total = 0, bytes = 0;
static double begun;
static volatile int done = 0;

static void on_signal(int s)
{
    (void)s;
    done = 1;
}

static double now(void)
{
    struct timeval t;

    gettimeofday(&t, NULL);
    return t.tv_sec + t.tv_usec * 1e-6;
}

static void line(int p, const char *text)
{
    printf("%10.3f  ", now() - begun);
    if (ports > 1) printf("%-12.12s  ", port_name[p]);
    printf("%s\n", text);
    fflush(stdout);
    if (++lines == most) done = 1;
}

/* What a message says; its length in bytes. */
static int describe(char *t, int status, int a, int b)
{
    static char *key[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    static char *mode[8] = {
        "all sound off", "reset controllers", "local control", "all notes off", "omni off", "omni on", "mono on", "poly on"
    };

    if (status < 0xf0) t += sprintf(t, "ch %2d  ", (status & 15) + 1);
    else t += sprintf(t, "       ");
    switch (status & 0xf0) {
    case MD_NOTEOFF: sprintf(t, "note off      %3d %s%d  velocity %d", a, key[a % 12], a / 12 - 2, b); return 3;
    case MD_NOTEON: sprintf(t, "note %s      %3d %s%d  velocity %d", b > 0 ? "on " : "off", a, key[a % 12], a / 12 - 2, b); return 3;
    case 0xa0: sprintf(t, "key pressure  %3d %s%d  %d", a, key[a % 12], a / 12 - 2, b); return 3;
    case MD_CONTROLCHANGE:
        if (a >= 120) sprintf(t, "%s  %d", mode[a - 120], b);
        else sprintf(t, "control       %3d = %d", a, b);
        return 3;
    case MD_PROGRAMCHANGE: sprintf(t, "program       %3d", a + 1); return 2;
    case 0xd0: sprintf(t, "pressure      %3d", a); return 2;
    case MD_PITCHBENDCHANGE: sprintf(t, "pitch bend    %d", (a | b << 7) - 8192); return 3;
    }
    switch (status) {
    case 0xf1: sprintf(t, "time code     piece %d, %d", a >> 4, a & 15); return 2;
    case MD_SONGPOSITIONPOINTER: sprintf(t, "song position beat %d, sixteenth %d", (a | b << 7) / 4 + 1, (a | b << 7) % 4 + 1); return 3;
    case MD_SONGSELECT: sprintf(t, "song select   %d", a + 1); return 2;
    case 0xf6: strcpy(t, "tune request"); return 1;
    case MD_TIMINGCLOCK: strcpy(t, "clock"); return 1;
    case MD_START: strcpy(t, "start"); return 1;
    case MD_CONTINUE: strcpy(t, "continue"); return 1;
    case MD_STOP: strcpy(t, "stop"); return 1;
    case 0xfe: strcpy(t, "active sensing"); return 1;
    case 0xff: strcpy(t, "system reset"); return 1;
    }
    sprintf(t, "system %02x", status);
    return 1;
}

/* The tempo, from four beats of clocks. */
static void clock_tick(int p)
{
    static double since[PORTS], last[PORTS];
    static int n[PORTS];
    double t = now();
    char text[80];

    clock_total++;
    if (t - last[p] > 1.0) n[p] = 0;
    last[p] = t;
    if (n[p] == 0) {
        since[p] = t;
        n[p] = 1;
        return;
    }
    if (++n[p] <= 96) return;
    if (t > since[p]) {
        sprintf(text, "       clock         %.1f beats a minute", 240.0 / (t - since[p]));
        line(p, text);
    }
    since[p] = t;
    n[p] = 1;
}

static void sysex(int p, MDevent *e)
{
    char text[160], *t = text;
    int i;

    bytes += e->msglen;
    t += sprintf(t, "       exclusive     %d bytes:", e->msglen);
    for (i = 0; i < e->msglen && i < 24 && e->sysexmsg != NULL; i++) t += sprintf(t, " %02x", e->sysexmsg[i] & 0xff);
    if (e->msglen > 24) strcpy(t, " ...");
    line(p, text);
}

static void message(int p, MDevent *e)
{
    int status = e->msg[0] & 0xff, a = e->msg[1] & 0x7f, b = e->msg[2] & 0x7f, n, i;
    char text[160], what[120];

    messages++;
    if (status == 0xf0) {
        sysex(p, e);
        return;
    }
    n = describe(what, status, a, b);
    bytes += n;
    if (status == MD_TIMINGCLOCK && !clocks) {
        clock_tick(p);
        return;
    }
    if (status == MD_TIMINGCLOCK) clock_total++;
    if (status == 0xfe && !sensing) return;
    text[0] = 0;
    if (hex) {
        for (i = 0; i < 3; i++)
            if (i < n) sprintf(text + 3 * i, "%02x ", i == 0 ? status : i == 1 ? a : b);
            else strcpy(text + 3 * i, "   ");
        strcat(text, " ");
    }
    strcat(text, what);
    line(p, text);
}

static void usage(void)
{
    fprintf(stderr, "usage: mididump [-l] [-x] [-c] [-a] [-n lines] [port ...]\n");
    exit(2);
}

int main(int argc, char **argv)
{
    int c, i, k, n, fd, top = -1, list = 0, wanted;
    char *name;
    fd_set r;
    MDevent e;

    while ((c = getopt(argc, argv, "lxcan:")) != -1) {
        switch (c) {
        case 'l': list = 1; break;
        case 'x': hex = 1; break;
        case 'c': clocks = 1; break;
        case 'a': sensing = 1; break;
        case 'n': most = atol(optarg); if (most < 1) usage(); break;
        default: usage();
        }
    }
    n = mdInit();
    for (i = 0; i < n; i++) {
        name = mdGetName(i);
        if (name == NULL) continue;
        if (list) {
            printf("%s\n", name);
            continue;
        }
        wanted = optind == argc && strcmp(name, "Software Synth") != 0;      /* it only plays */
        for (k = optind; k < argc; k++) if (strcmp(name, argv[k]) == 0) wanted = 1;
        if (!wanted || ports == PORTS) continue;
        port[ports] = mdOpenInPort(name);
        if (port[ports] == NULL) {
            fprintf(stderr, "mididump: cannot open %s\n", name);
            continue;
        }
        mdSetStampMode(port[ports], MD_NOSTAMP);
        port_name[ports++] = strdup(name);
    }
    if (list) return 0;
    if (ports == 0) {
        fprintf(stderr, "mididump: no such MIDI port; mididump -l lists them, startmidi makes one\n");
        return 1;
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    begun = now();
    fprintf(stderr, "Listening to");
    for (i = 0; i < ports; i++) fprintf(stderr, "%s %s", i ? "," : "", port_name[i]);
    fprintf(stderr, ". Control-C stops.\n");
    while (!done && ports > 0) {
        FD_ZERO(&r);
        for (i = 0; i < ports; i++) {
            fd = mdGetFd(port[i]);
            FD_SET(fd, &r);
            if (fd > top) top = fd;
        }
        if (select(top + 1, &r, NULL, NULL, NULL) < 0) {
            if (errno == EINTR) continue;
            perror("select");
            break;
        }
        for (i = 0; i < ports && !done; i++) {
            if (!FD_ISSET(mdGetFd(port[i]), &r)) continue;
            e.sysexmsg = NULL;
            e.msglen = 0;
            if (mdReceive(port[i], &e, 1) < 1) {
                fprintf(stderr, "mididump: %s is gone\n", port_name[i]);
                mdClosePort(port[i]);
                ports--;
                for (k = i; k < ports; k++) port[k] = port[k + 1], port_name[k] = port_name[k + 1];
                break;
            }
            message(i, &e);
            if ((e.msg[0] & 0xff) == 0xf0 && e.sysexmsg != NULL) mdFree(e.sysexmsg);
        }
    }
    for (i = 0; i < ports; i++) mdClosePort(port[i]);
    fprintf(stderr, "%ld messages, %ld of them clocks, %ld bytes in %.1f seconds\n", messages, clock_total, bytes, now() - begun);
    return 0;
}

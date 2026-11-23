/*
 * bluealsa's PCMs (bluez-alsa 4): what bt_bluez.c mirrors of them, and
 * opening one for the route's thread (route_opener) on a connection of its
 * own: libdbus connections are not shared between threads here.
 */
#pragma once

#define BLUEALSA "org.bluealsa"
#define BLUEALSA_PCM_IF "org.bluealsa.PCM1"
#define BLUEALSA_ROOT "/org/bluealsa"
#define BLUEALSA_A2DP_SOURCE "A2DP-source"	/* we are the source: headphones */
#define BLUEALSA_S16_LE 0x8210			/* signed, 16 bits in 2 bytes, LE */

/* PCM1.Open() of the PCM at path: its FIFO and control socket (ours to
 * close), 0; -1 on an error (logged) */
int bluealsa_open(const char *path, int *pcm_fd, int *ctrl_fd);

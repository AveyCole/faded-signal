// Wi-Fi MIDI for 3DS homebrew: an RTP-MIDI (AppleMIDI) session listener, with a Bonjour announcement. See wifimidi.h.
//
//   control port 5004, data port 5005 (UDP). A computer invites us on both (IN); we accept (OK). It keeps the clocks
//   in step (CK 0 -> our CK 1). MIDI goes both ways in RTP packets (payload type 0x61) on the data port.
//   Bonjour: we announce "_apple-midi._udp" records on 224.0.0.251:5353 now and then, and again when asked.
#include "wifimidi.h"
#include <3ds.h>
#include <string.h>
#include <stdio.h>
#include <malloc.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define SOC_SIZE 0x100000
#define CTRL_PORT WM_PORT
#define DATA_PORT (WM_PORT + 1)
#define MDNS_PORT 5353

static u32 *socBuf;
static bool socOk;
static Thread th;
static volatile bool running;
static volatile wm_state_t state = WM_OFF;
static char myName[48] = "3DS";
static char hostName[32] = "3ds";
static char ipText[20] = "";
static char peerName[48] = "";
static int fdCtrl = -1, fdData = -1, fdMdns = -1;
static u32 myIp;          // network order
static u32 mySsrc;
static u32 peerSsrc, peerToken;
static struct sockaddr_in peerCtrl, peerData;
static bool haveCtrl, haveData;
static u16 seq;
static u64 lastHeard;     // ticks: the last packet from the peer
static u32 nCtrl, nData, nIn, nMidi;   // (the status line's counters: what arrived)
static char lastCmd[3] = "--";

// ---------------------------------------------------------------- queues (single producer, single consumer each)
#define QN 512
typedef struct { u8 m[QN][3]; volatile u32 w, r; } Ring;
static Ring outMain, outAudio, in;

static void ring_put(Ring *q, u8 a, u8 b, u8 c) {
	u32 w = q->w;
	if (w - q->r >= QN) return;   // full: dropped
	q->m[w % QN][0] = a; q->m[w % QN][1] = b; q->m[w % QN][2] = c;
	__sync_synchronize();
	q->w = w + 1;
}
static bool ring_get(Ring *q, u8 *m) {
	u32 r = q->r;
	if (r == q->w) return false;
	__sync_synchronize();
	m[0] = q->m[r % QN][0]; m[1] = q->m[r % QN][1]; m[2] = q->m[r % QN][2];
	q->r = r + 1;
	return true;
}

void wm_send(u8 st, u8 d1, u8 d2)       { if (state == WM_CONNECTED) ring_put(&outMain, st, d1, d2); }
void wm_send_audio(u8 st, u8 d1, u8 d2) { if (state == WM_CONNECTED) ring_put(&outAudio, st, d1, d2); }
static LightLock anyLock = 1;   // (unlocked: LightLock_Init's value)
void wm_send_any(u8 st, u8 d1, u8 d2) {
	if (state != WM_CONNECTED) return;
	LightLock_Lock(&anyLock);
	ring_put(&outMain, st, d1, d2);
	LightLock_Unlock(&anyLock);
}
bool wm_poll(u8 msg[3]) { return ring_get(&in, msg); }

wm_state_t wm_state(void) { return state; }
const char *wm_ip(void) { return ipText; }
const char *wm_peer(void) { return state == WM_CONNECTED ? peerName : ""; }
const char *wm_state_text(void) {
	switch (state) {
	case WM_OFF: return "OFF";
	case WM_NO_WIFI: return "NO WI-FI";
	case WM_WAITING: return "WAITING";
	case WM_CONNECTED: return "CONNECTED";
	default: return "FAILED";
	}
}

// ---------------------------------------------------------------- helpers
static u64 now100us(void) { return svcGetSystemTick() / (SYSCLOCK_ARM11 / 10000); }
static void put32(u8 *p, u32 v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void put64(u8 *p, u64 v) { put32(p, (u32)(v >> 32)); put32(p + 4, (u32)v); }
static u32 get32(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static int udp_socket(u16 port) {
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0) return -1;
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in a; memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = INADDR_ANY;
	if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0) { close(fd); return -1; }
	int fl = fcntl(fd, F_GETFL, 0);   // (non-blocking twice over: the flag, and MSG_DONTWAIT on every read)
	fcntl(fd, F_SETFL, (fl < 0 ? 0 : fl) | O_NONBLOCK);
	return fd;
}

// ---------------------------------------------------------------- the session (AppleMIDI)
static void session_reply(int fd, const struct sockaddr_in *to, const char *cmd, u32 token) {
	u8 b[96];
	int n = 0;
	b[n++] = 0xFF; b[n++] = 0xFF; b[n++] = cmd[0]; b[n++] = cmd[1];
	put32(b + n, 2); n += 4;            // protocol version
	put32(b + n, token); n += 4;
	put32(b + n, mySsrc); n += 4;
	if (cmd[0] != 'B') { int l = strlen(myName); memcpy(b + n, myName, l + 1); n += l + 1; }
	sendto(fd, b, n, 0, (const struct sockaddr *)to, sizeof(*to));
}

static void parse_midi(const u8 *b, int len);

static void on_packet(int fd, const u8 *b, int n, const struct sockaddr_in *from, bool data) {
	if (data) nData++; else nCtrl++;
	if (n >= 4 && b[0] == 0xFF && b[1] == 0xFF) {
		char c0 = b[2], c1 = b[3];
		lastCmd[0] = c0; lastCmd[1] = c1;
		if (c0 == 'I' && c1 == 'N' && n >= 16) {          // an invitation
			u32 token = get32(b + 8), ssrc = get32(b + 12);
			if (!data) {
				peerToken = token; peerSsrc = ssrc; peerCtrl = *from; haveCtrl = true; haveData = false;
				int l = n - 16; if (l > (int)sizeof(peerName) - 1) l = sizeof(peerName) - 1;
				if (l > 0) { memcpy(peerName, b + 16, l); peerName[l] = 0; } else strcpy(peerName, "computer");
			} else {
				peerData = *from; haveData = true;   // (the data port's invitation: connected, whatever came first)
				if (!haveCtrl || ssrc != peerSsrc) { peerSsrc = ssrc; peerToken = token; }
			}
			session_reply(fd, from, "OK", token);
			nIn++;
			if (haveData) { state = WM_CONNECTED; lastHeard = svcGetSystemTick(); seq = (u16)mySsrc; }
		} else if (c0 == 'B' && c1 == 'Y' && n >= 16) {   // the end
			if (get32(b + 12) == peerSsrc) { haveCtrl = haveData = false; peerName[0] = 0; state = WM_WAITING; }
		} else if (c0 == 'C' && c1 == 'K' && n >= 36 && data) {   // clock sync: answer their first
			lastHeard = svcGetSystemTick();
			if (b[8] == 0) {
				u8 r[36];
				memcpy(r, b, 36);
				put32(r + 4, mySsrc);
				r[8] = 1;
				put64(r + 20, now100us());
				sendto(fd, r, 36, 0, (const struct sockaddr *)from, sizeof(*from));
			}
		}
		return;
	}
	if (data && n >= 13 && (b[0] & 0xC0) == 0x80 && (b[1] & 0x7F) == 0x61) {   // RTP-MIDI
		lastHeard = svcGetSystemTick();
		if (state != WM_CONNECTED) { peerData = *from; haveData = true; state = WM_CONNECTED; }   // (MIDI from a session we missed the start of)
		int p = 12 + (b[0] & 0x0F) * 4;
		if (b[0] & 0x10) {   // a header extension
			if (p + 4 > n) return;
			p += 4 + ((b[p + 2] << 8 | b[p + 3]) * 4);
		}
		nMidi++;
		if (p < n) parse_midi(b + p, n - p);
	}
}

static int data_len(u8 st) {
	if (st >= 0xF8) return 0;
	switch (st & 0xF0) {
	case 0xC0: case 0xD0: return 1;
	case 0xF0:
		if (st == 0xF1 || st == 0xF3) return 1;
		if (st == 0xF2) return 2;
		return 0;
	default: return 2;
	}
}

static void parse_midi(const u8 *b, int n) {
	int p = 0;
	u8 flags = b[p];
	int len = flags & 0x0F;
	if (flags & 0x80) { if (n < 2) return; len = (len << 8) | b[1]; p = 2; } else p = 1;
	int end = p + len; if (end > n) end = n;
	bool first = true;
	u8 running = 0;
	while (p < end) {
		if (!first || (flags & 0x20)) {   // a delta time (1..4 bytes)
			for (int k = 0; k < 4 && p < end; k++) if (!(b[p++] & 0x80)) break;
		}
		first = false;
		if (p >= end) break;
		u8 st = b[p];
		if (st & 0x80) {
			p++;
			if (st == 0xF0 || st == 0xF7 || st == 0xF4) {   // SysEx (or a segment of it): skipped
				while (p < end && b[p] != 0xF7 && b[p] != 0xF0 && b[p] != 0xF4) p++;
				if (p < end) p++;
				continue;
			}
			if (st < 0xF0) running = st;
			else if (st < 0xF8) running = 0;
		} else {
			if (!running) break;
			st = running;
		}
		int dl = data_len(st);
		u8 d[2] = { 0, 0 };
		for (int k = 0; k < dl && p < end; k++) d[k] = b[p++] & 0x7F;
		ring_put(&in, st, d[0], d[1]);
	}
}

static void send_queued(void) {
	if (state != WM_CONNECTED || !haveData) { outMain.r = outMain.w; outAudio.r = outAudio.w; return; }
	u8 pk[1024];
	int n = 0, cnt = 0;
	pk[n++] = 0x80; pk[n++] = 0x61;
	pk[n++] = seq >> 8; pk[n++] = (u8)seq;
	put32(pk + n, (u32)now100us()); n += 4;
	put32(pk + n, mySsrc); n += 4;
	int hdr = n; n += 2;   // the command section's header (long form)
	u8 m[3];
	for (int pass = 0; pass < 2; pass++) {
		Ring *q = pass ? &outMain : &outAudio;
		while (n < (int)sizeof(pk) - 8 && ring_get(q, m)) {
			if (cnt) pk[n++] = 0x00;   // the delta time: now
			pk[n++] = m[0];
			int dl = data_len(m[0]);
			for (int k = 0; k < dl; k++) pk[n++] = m[1 + k] & 0x7F;
			cnt++;
		}
	}
	if (!cnt) return;
	int len = n - hdr - 2;
	pk[hdr] = 0x80 | ((len >> 8) & 0x0F);   // B: the long form; no journal, no first delta
	pk[hdr + 1] = (u8)len;
	sendto(fdData, pk, n, 0, (struct sockaddr *)&peerData, sizeof(peerData));
	seq++;
}

// ---------------------------------------------------------------- Bonjour (mDNS)
static int dns_name(u8 *b, const char *const *labels, int nl) {
	int n = 0;
	for (int i = 0; i < nl; i++) {
		int l = strlen(labels[i]); if (l > 63) l = 63;
		b[n++] = (u8)l; memcpy(b + n, labels[i], l); n += l;
	}
	b[n++] = 0;
	return n;
}
static int dns_rr(u8 *b, const char *const *name, int nl, u16 type, bool flush, u32 ttl) {
	int n = dns_name(b, name, nl);
	b[n++] = type >> 8; b[n++] = (u8)type;
	b[n++] = flush ? 0x80 : 0x00; b[n++] = 0x01;   // class IN
	put32(b + n, ttl); n += 4;
	return n;   // (the caller adds the length and the data)
}

static void mdns_announce(void) {
	if (fdMdns < 0 || !myIp) return;
	u8 b[512];
	int n = 12;
	const char *svc[] = { "_apple-midi", "_udp", "local" };
	const char *inst[] = { myName, "_apple-midi", "_udp", "local" };
	const char *host[] = { hostName, "local" };
	const char *meta[] = { "_services", "_dns-sd", "_udp", "local" };
	u8 rd[128]; int rl, k;
	memset(b, 0, 12);
	b[2] = 0x84;   // a response, authoritative
	// PTR _services._dns-sd._udp.local -> _apple-midi._udp.local
	n += dns_rr(b + n, meta, 4, 12, false, 4500); rl = dns_name(rd, svc, 3);
	b[n++] = rl >> 8; b[n++] = (u8)rl; memcpy(b + n, rd, rl); n += rl;
	// PTR _apple-midi._udp.local -> the instance
	n += dns_rr(b + n, svc, 3, 12, false, 4500); rl = dns_name(rd, inst, 4);
	b[n++] = rl >> 8; b[n++] = (u8)rl; memcpy(b + n, rd, rl); n += rl;
	// SRV the instance -> the host, port 5004
	n += dns_rr(b + n, inst, 4, 33, true, 120);
	rd[0] = rd[1] = rd[2] = rd[3] = 0; rd[4] = CTRL_PORT >> 8; rd[5] = CTRL_PORT & 0xFF;
	rl = 6 + dns_name(rd + 6, host, 2);
	b[n++] = rl >> 8; b[n++] = (u8)rl; memcpy(b + n, rd, rl); n += rl;
	// TXT the instance: empty
	n += dns_rr(b + n, inst, 4, 16, true, 4500);
	b[n++] = 0; b[n++] = 1; b[n++] = 0;
	// A the host
	n += dns_rr(b + n, host, 2, 1, true, 120);
	b[n++] = 0; b[n++] = 4; memcpy(b + n, &myIp, 4); n += 4;
	k = 5; b[6] = 0; b[7] = (u8)k;   // the answer count
	struct sockaddr_in to; memset(&to, 0, sizeof(to));
	to.sin_family = AF_INET; to.sin_port = htons(MDNS_PORT); to.sin_addr.s_addr = inet_addr("224.0.0.251");
	sendto(fdMdns, b, n, 0, (struct sockaddr *)&to, sizeof(to));
}

// a name in a DNS message, lowercase and dotted, following pointers
static int read_name(const u8 *b, int n, int p, char *out, int max) {
	int o = 0, jumps = 0, ret = -1;
	while (p < n && jumps < 8) {
		u8 l = b[p];
		if (l == 0) { if (ret < 0) ret = p + 1; break; }
		if ((l & 0xC0) == 0xC0) {
			if (p + 1 >= n) return -1;
			if (ret < 0) ret = p + 2;
			p = ((l & 0x3F) << 8) | b[p + 1];
			jumps++;
			continue;
		}
		p++;
		for (int i = 0; i < l && p < n; i++, p++) if (o < max - 2) { char c = b[p]; out[o++] = (c >= 'A' && c <= 'Z') ? c + 32 : c; }
		if (o < max - 1) out[o++] = '.';
	}
	out[o] = 0;
	return ret;
}

static void mdns_input(const u8 *b, int n) {
	if (n < 12 || (b[2] & 0x80)) return;   // queries only
	int qd = b[4] << 8 | b[5], p = 12;
	char name[128];
	for (int q = 0; q < qd && p < n; q++) {
		p = read_name(b, n, p, name, sizeof(name));
		if (p < 0) return;
		p += 4;
		if (strstr(name, "_apple-midi._udp.local") || strstr(name, "_services._dns-sd._udp.local") ||
		    !strncmp(name, hostName, strlen(hostName))) { mdns_announce(); return; }
	}
}

// ---------------------------------------------------------------- the thread
static void net_thread(void *arg) {
	(void)arg;
	u64 nextAnnounce = 0, lastIpCheck = 0;
	int announces = 0;
	u8 buf[1500];
	while (running) {
		u64 t = svcGetSystemTick();
		if (!myIp || t - lastIpCheck > (u64)SYSCLOCK_ARM11 * 3) {   // the network: up, down, a new address
			lastIpCheck = t;
			u32 ip = (u32)gethostid();
			static int zeros;   // (one 0 is a blip, not the network gone: a session survives it)
			zeros = ip ? 0 : zeros + 1;
			if (ip != myIp && (ip || zeros > 3)) {
				myIp = ip;
				if (ip) {
					struct in_addr a; a.s_addr = ip;
					snprintf(ipText, sizeof(ipText), "%s", inet_ntoa(a));
					snprintf(hostName, sizeof(hostName), "faded-3ds-%u", (unsigned)((ip >> 24) & 0xFF));
					announces = 0; nextAnnounce = t;
					if (state == WM_NO_WIFI) state = WM_WAITING;
				} else { ipText[0] = 0; haveCtrl = haveData = false; state = WM_NO_WIFI; }
			}
		}
		if (!myIp) { svcSleepThread(100000000LL); continue; }
		struct sockaddr_in from; socklen_t fl;
		int r;
		for (int k = 0; k < 16; k++) {
			fl = sizeof(from); r = recvfrom(fdCtrl, buf, sizeof(buf), MSG_DONTWAIT, (struct sockaddr *)&from, &fl);
			if (r <= 0) break;
			on_packet(fdCtrl, buf, r, &from, false);
		}
		for (int k = 0; k < 32; k++) {
			fl = sizeof(from); r = recvfrom(fdData, buf, sizeof(buf), MSG_DONTWAIT, (struct sockaddr *)&from, &fl);
			if (r <= 0) break;
			on_packet(fdData, buf, r, &from, true);
		}
		if (fdMdns >= 0)
			for (int k = 0; k < 8; k++) {
				fl = sizeof(from); r = recvfrom(fdMdns, buf, sizeof(buf), MSG_DONTWAIT, (struct sockaddr *)&from, &fl);
				if (r <= 0) break;
				mdns_input(buf, r);
			}
		send_queued();
		if (t >= nextAnnounce) {   // a few times quickly, then every half minute
			mdns_announce();
			announces++;
			nextAnnounce = t + (u64)SYSCLOCK_ARM11 * (announces < 4 ? 1 : 30);
		}
		// a computer that went away without a goodbye: rtpMIDI syncs every 10 s or so
		if (state == WM_CONNECTED && t - lastHeard > (u64)SYSCLOCK_ARM11 * 60) { haveCtrl = haveData = false; peerName[0] = 0; state = WM_WAITING; }
		svcSleepThread(1000000LL);   // 1 ms
	}
}

bool wm_start(const char *name) {
	if (running) return true;
	snprintf(myName, sizeof(myName), "%s", name && *name ? name : "3DS");
	if (!socOk) {
		socBuf = (u32 *)memalign(0x1000, SOC_SIZE);
		if (!socBuf) { state = WM_FAILED; return false; }
		if (R_FAILED(socInit(socBuf, SOC_SIZE))) { free(socBuf); socBuf = NULL; state = WM_FAILED; return false; }
		socOk = true;
	}
	fdCtrl = udp_socket(CTRL_PORT);
	fdData = udp_socket(DATA_PORT);
	fdMdns = udp_socket(MDNS_PORT);
	if (fdCtrl < 0 || fdData < 0) { wm_stop(); state = WM_FAILED; return false; }
	if (fdMdns >= 0) {
		struct ip_mreq mr;
		mr.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
		mr.imr_interface.s_addr = INADDR_ANY;
		setsockopt(fdMdns, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof(mr));   // (if refused: announcements only)
		u8 ttl = 255;
		setsockopt(fdMdns, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
	}
	mySsrc = (u32)svcGetSystemTick() ^ 0x5EED3D5u;
	myIp = 0;
	haveCtrl = haveData = false;
	state = WM_NO_WIFI;
	running = true;
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	th = threadCreate(net_thread, NULL, 16 * 1024, prio - 1, -2, false);
	if (!th) { running = false; wm_stop(); state = WM_FAILED; return false; }
	return true;
}

void wm_stop(void) {
	if (running) {
		running = false;
		threadJoin(th, U64_MAX);
		threadFree(th);
		th = NULL;
	}
	if (fdCtrl >= 0 && haveCtrl) session_reply(fdCtrl, &peerCtrl, "BY", 0);
	if (fdCtrl >= 0) close(fdCtrl);
	if (fdData >= 0) close(fdData);
	if (fdMdns >= 0) close(fdMdns);
	fdCtrl = fdData = fdMdns = -1;
	haveCtrl = haveData = false;
	peerName[0] = 0;
	if (socOk) { socExit(); free(socBuf); socBuf = NULL; socOk = false; }
	state = WM_OFF;
}

const char *wm_debug(void) {
	static char s[72];
	snprintf(s, sizeof(s), "rx ctl %lu dat %lu  inv %lu  midi %lu  last %s", (unsigned long)nCtrl, (unsigned long)nData, (unsigned long)nIn, (unsigned long)nMidi, lastCmd);
	return s;
}

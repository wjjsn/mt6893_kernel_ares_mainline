// SPDX-License-Identifier: GPL-2.0-only
/* One controller, one bounded poll using Linux NFC generic netlink. */
#include <errno.h>
#include <linux/genetlink.h>
#include <linux/nfc.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

struct packet {
	struct nlmsghdr n;
	struct genlmsghdr g;
	unsigned char attrs[4096];
};
static unsigned seq;
static int fd;

static void attr(struct packet *p, int type, const void *v, size_t len)
{
	struct nlattr *a = (void *)((char *)p + p->n.nlmsg_len);
	a->nla_type = type;
	a->nla_len = NLA_HDRLEN + len;
	memcpy((char *)a + NLA_HDRLEN, v, len);
	p->n.nlmsg_len += NLA_ALIGN(a->nla_len);
}

static int value(const struct nlmsghdr *n, int type, size_t size)
{
	int left = (int)n->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;
	const char *pos = (const char *)n + NLMSG_HDRLEN + GENL_HDRLEN;
	while (left >= NLA_HDRLEN) {
		const struct nlattr *a = (const void *)pos;
		if (a->nla_len < NLA_HDRLEN || a->nla_len > left)
			return -EBADMSG;
		if (a->nla_type == type && a->nla_len == NLA_HDRLEN + size) {
			int result = 0;
			memcpy(&result, pos + NLA_HDRLEN, size);
			return result;
		}
		left -= NLA_ALIGN(a->nla_len);
		pos += NLA_ALIGN(a->nla_len);
	}
	return -ENODATA;
}

static int request(int family, int cmd)
{
	int lookup = family == GENL_ID_CTRL, dump = !lookup && cmd == NFC_CMD_GET_TARGET;
	struct packet p = {
		.n = { .nlmsg_type = family, .nlmsg_seq = ++seq, .nlmsg_len = NLMSG_HDRLEN + GENL_HDRLEN,
		       .nlmsg_flags = NLM_F_REQUEST | (dump ? NLM_F_DUMP : lookup ? 0 : NLM_F_ACK) },
		.g = { .cmd = cmd, .version = NFC_GENL_VERSION },
	};
	struct sockaddr_nl kernel = { .nl_family = AF_NETLINK };
	uint32_t index = 0, mask = NFC_PROTO_MIFARE_MASK | NFC_PROTO_ISO14443_MASK |
		NFC_PROTO_ISO14443_B_MASK | NFC_PROTO_FELICA_MASK | NFC_PROTO_ISO15693_MASK;
	int found = 0;
	if (lookup)
		attr(&p, CTRL_ATTR_FAMILY_NAME, NFC_GENL_NAME, sizeof(NFC_GENL_NAME));
	else {
		attr(&p, NFC_ATTR_DEVICE_INDEX, &index, sizeof(index));
		if (cmd == NFC_CMD_START_POLL)
			attr(&p, NFC_ATTR_IM_PROTOCOLS, &mask, sizeof(mask));
	}
	if (sendto(fd, &p, p.n.nlmsg_len, 0, (void *)&kernel, sizeof(kernel)) < 0)
		return -errno;
	for (;;) {
		int len = recv(fd, &p, sizeof(p), MSG_TRUNC);
		if (len < 0)
			return -errno;
		if (!len || len > (int)sizeof(p))
			return -EMSGSIZE;
		for (struct nlmsghdr *n = &p.n; NLMSG_OK(n, len); n = NLMSG_NEXT(n, len)) {
			if (n->nlmsg_seq != seq)
				continue;
			if (n->nlmsg_type == NLMSG_ERROR)
				return n->nlmsg_len >= NLMSG_LENGTH(sizeof(struct nlmsgerr)) ?
					((struct nlmsgerr *)NLMSG_DATA(n))->error : -EBADMSG;
			if (n->nlmsg_type == NLMSG_DONE)
				return (n->nlmsg_flags & NLM_F_DUMP_INTR) ? -EINTR : found;
			if (lookup)
				return value(n, CTRL_ATTR_FAMILY_ID, 2);
			if (dump) {
				int id = value(n, NFC_ATTR_TARGET_INDEX, 4);
				int proto = value(n, NFC_ATTR_PROTOCOLS, 4);
				if (id < 0 || proto <= 0)
					return -EBADMSG;
				printf("NFC target=%d protocols=0x%x\n", id, proto);
				found++;
			}
		}
	}
}

int main(void)
{
	struct timeval timeout = { .tv_sec = 8 };
	fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
	if (fd < 0 || setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout))) {
		perror("netlink");
		return 1;
	}
	int family = request(GENL_ID_CTRL, CTRL_CMD_GETFAMILY);
	int ret = family < 0 ? family : request(family, NFC_CMD_DEV_UP);
	if (!ret) {
		puts("nfc0 up; present tag within 8 seconds");
		fflush(stdout);
		ret = request(family, NFC_CMD_START_POLL);
		if (!ret) {
			for (int i = 0; i < 16 && !ret; i++) {
				usleep(500000);
				ret = request(family, NFC_CMD_GET_TARGET);
			}
			if (!ret)
				ret = -ETIMEDOUT;
			request(family, NFC_CMD_STOP_POLL);
		}
		int down = request(family, NFC_CMD_DEV_DOWN);
		if (down < 0)
			fprintf(stderr, "nfc0 down: %s\n", strerror(-down));
		if (ret > 0 && !down)
			return 0;
		if (ret > 0)
			ret = down;
	}
	fprintf(stderr, "NFC: %s\n", strerror(-ret));
	return 1;
}

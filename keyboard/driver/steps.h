/* SPDX-License-Identifier: GPL-2.0 */
struct px13_steps {
	unsigned char percent[100];
	unsigned int count;
};

static int parse_steps(const char *s, size_t n, struct px13_steps *out)
{
	struct px13_steps tmp = {};
	size_t pos = 0;
	unsigned int last = 0;

	if (n && s[n - 1] == '\n')
		n--;
	/* Empty storage means exact OEM codes. Only an explicit token selects it. */
	if (n == 7 && !memcmp(s, "factory", 7)) {
		*out = tmp;
		return 0;
	}
	if (!n || n > 300)
		return -EINVAL;
	while (pos < n) {
		unsigned int p = 0;

		if (s[pos] == '0')
			return -EINVAL;
		while (pos < n && s[pos] >= '0' && s[pos] <= '9') {
			p = 10 * p + s[pos++] - '0';
			if (p > 100)
				return -EINVAL;
		}
		if (p <= last || tmp.count >= 100)
			return -EINVAL;
		tmp.percent[tmp.count++] = p;
		last = p;
		if (pos < n && (s[pos++] != ',' || pos == n))
			return -EINVAL;
	}
	*out = tmp;
	return 0;
}

/* direction 0 cycles, +1 and -1 saturate. Off is implicit. */
static inline int next_step(const struct px13_steps *steps, int value, int direction)
{
	unsigned int i;
	int prev = 0;

	for (i = 0; i < (steps->count ? steps->count : 3); i++) {
		int code = steps->count ? (steps->percent[i] * 255 + 50) / 100 :
					  (int)(i + 1) * 85;

		if (direction < 0 && code >= value)
			return prev;
		if (direction >= 0 && code > value)
			return code;
		prev = code;
	}
	return direction > 0 ? value : direction < 0 ? prev : 0;
}

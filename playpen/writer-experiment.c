/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Writer experiment (plan P01): parse one text operator and one
 * image placement in a small original PDF, serialize a controlled
 * modification in C17, and reopen the result with Poppler.
 *
 * This is evidence for plans P04/P05, not the writer itself. The
 * parser is deliberately shallow: it scans indirect objects,
 * reads direct /Length values and a few dictionary keys, decodes
 * Flate streams through GIO, and rejects anything else (xref or
 * object streams, indirect lengths, predictors, encryption) with
 * a specific message. The input file is only ever read; the
 * output is written to the path given on the command line.
 *
 *   writer-experiment INPUT.pdf OUTPUT.pdf
 *
 * The controlled modification: the literal text operand
 * "(tam-taos fixture)" becomes "(tam-taos rewritten)", and every
 * pixel of the /Im1 image becomes (0, 180, 0). Success requires
 * the input bytes to be unchanged afterwards and the output to
 * reopen through src/document.c with the new text and colour. */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <gio/gio.h>

#include "document.h"

#define OLD_TEXT "(tam-taos fixture)"
#define NEW_TEXT "(tam-taos rewritten)"
#define IMAGE_NAME "/Im1"
#define MAX_FILE_BYTES (64u * 1024u * 1024u)
#define MAX_STREAM_BYTES (16u * 1024u * 1024u)
#define MAX_OBJECTS 64

static char errbuf[256];

static bool fail(const char *msg)
{
	snprintf(errbuf, sizeof(errbuf), "%s", msg);
	return false;
}

struct buf {
	uint8_t *data;
	size_t len, cap;
};

static bool buf_put(struct buf *b, const void *src, size_t n)
{
	if (b->len + n > b->cap) {
		size_t cap = b->cap != 0 ? b->cap : 4096;
		while (cap < b->len + n) {
			if (cap > SIZE_MAX / 2)
				return fail("output buffer overflow");
			cap *= 2;
		}
		uint8_t *p = realloc(b->data, cap);
		if (p == NULL)
			return fail("out of memory");
		b->data = p;
		b->cap = cap;
	}
	memcpy(b->data + b->len, src, n);
	b->len += n;
	return true;
}

static bool buf_puts(struct buf *b, const char *s)
{
	return buf_put(b, s, strlen(s));
}

static bool buf_printf(struct buf *b, const char *fmt, size_t value)
{
	char tmp[64];
	int n = snprintf(tmp, sizeof(tmp), fmt, value);
	if (n < 0 || (size_t)n >= sizeof(tmp))
		return fail("formatting failed");
	return buf_put(b, tmp, (size_t)n);
}

static bool read_all(const char *path, struct buf *b)
{
	FILE *f = fopen(path, "rb");
	if (f == NULL)
		return fail("cannot open input file");
	uint8_t chunk[8192];
	size_t n;
	while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) {
		if (b->len + n > MAX_FILE_BYTES) {
			fclose(f);
			return fail("input file too large for the experiment");
		}
		if (!buf_put(b, chunk, n)) {
			fclose(f);
			return false;
		}
	}
	bool ok = ferror(f) == 0;
	fclose(f);
	return ok ? true : fail("failed reading input file");
}

static bool write_all(const char *path, const struct buf *b)
{
	FILE *f = fopen(path, "wb");
	if (f == NULL)
		return fail("cannot open output file");
	if (b->len > 0 && fwrite(b->data, 1, b->len, f) != b->len) {
		fclose(f);
		return fail("failed writing output file");
	}
	if (fclose(f) != 0)
		return fail("failed closing output file");
	return true;
}

/* Byte-range search inside [start, start+span). Returns the offset
 * or SIZE_MAX. */
static size_t find_bytes(const uint8_t *base, size_t start, size_t span,
	const char *needle)
{
	size_t nlen = strlen(needle);
	if (nlen == 0 || span < nlen)
		return SIZE_MAX;
	for (size_t i = start; i + nlen <= start + span; i++) {
		if (memcmp(base + i, needle, nlen) == 0)
			return i;
	}
	return SIZE_MAX;
}

/* Helpers over a byte slice (pointer + length). */

static void skip_ws(const uint8_t *p, size_t len, size_t *pos)
{
	while (*pos < len && isspace(p[*pos]))
		(*pos)++;
}

static bool slice_uint(const uint8_t *p, size_t len, size_t *pos, long *value)
{
	skip_ws(p, len, pos);
	size_t i = *pos;
	long v = 0;
	bool any = false;
	while (i < len && isdigit(p[i])) {
		v = v * 10 + (p[i] - '0');
		if (v > 100000000L)
			return false;
		i++;
		any = true;
	}
	if (!any)
		return false;
	*value = v;
	*pos = i;
	return true;
}

/* Find "key" in a slice, then parse the indirect reference
 * "N G R" that follows it. */
static bool find_ref(const uint8_t *p, size_t len, const char *key,
	long *num)
{
	size_t at = find_bytes(p, 0, len, key);
	if (at == SIZE_MAX)
		return false;
	size_t pos = at + strlen(key);
	long gen = 0;
	if (!slice_uint(p, len, &pos, num) ||
		!slice_uint(p, len, &pos, &gen))
		return false;
	skip_ws(p, len, &pos);
	return pos < len && p[pos] == 'R';
}

/* Find a direct integer value after "key" in a slice. *vstart and
 * *vend (when non-NULL) receive the digit range. */
static bool find_direct_int(const uint8_t *p, size_t len, const char *key,
	long *value, size_t *vstart, size_t *vend)
{
	size_t at = find_bytes(p, 0, len, key);
	if (at == SIZE_MAX)
		return false;
	size_t pos = at + strlen(key);
	skip_ws(p, len, &pos);
	if (vstart != NULL)
		*vstart = pos;
	if (!slice_uint(p, len, &pos, value))
		return false;
	/* An "R" right after the number means an indirect value. */
	size_t peek = pos;
	skip_ws(p, len, &peek);
	if (peek < len && p[peek] == 'R')
		return false;
	if (vend != NULL)
		*vend = pos;
	return true;
}

static bool slice_has(const uint8_t *p, size_t len, const char *needle)
{
	return find_bytes(p, 0, len, needle) != SIZE_MAX;
}

struct pdf_object {
	long num, gen;
	size_t body_start; /* just after the "obj" keyword */
	size_t body_end;   /* at the "endobj" keyword */
	size_t dict_at;    /* offset of "<<" within the whole file */
	size_t dict_len;
	bool is_stream;
	size_t stream_at; /* first stream byte */
	size_t stream_len;
};

static struct pdf_object objects[MAX_OBJECTS];
static size_t n_objects;

/* Scan for "N G obj ... endobj" at line starts. Offsets are into
 * the input buffer. Stream lengths come from direct /Length
 * values, checked against the following endstream. */
static bool parse_objects(const struct buf *in)
{
	n_objects = 0;
	size_t i = 0;
	while (i < in->len) {
		if (!isdigit(in->data[i]) ||
			(i > 0 && in->data[i - 1] != '\n')) {
			i++;
			continue;
		}
		size_t pos = i;
		long num = 0, gen = 0;
		if (!slice_uint(in->data, in->len, &pos, &num) ||
			!slice_uint(in->data, in->len, &pos, &gen)) {
			i++;
			continue;
		}
		skip_ws(in->data, in->len, &pos);
		if (pos + 3 > in->len ||
			memcmp(in->data + pos, "obj", 3) != 0) {
			i++;
			continue;
		}
		if (n_objects >= MAX_OBJECTS)
			return fail("too many objects for the experiment");
		struct pdf_object *o = &objects[n_objects];
		memset(o, 0, sizeof(*o));
		o->num = num;
		o->gen = gen;
		o->body_start = pos + 3;
		size_t end = find_bytes(in->data, o->body_start,
			in->len - o->body_start, "endobj");
		if (end == SIZE_MAX)
			return fail("unterminated indirect object");
		o->body_end = end;
		size_t dict = find_bytes(in->data, o->body_start,
			end - o->body_start, "<<");
		if (dict != SIZE_MAX) {
			size_t dend = find_bytes(in->data, dict,
				end - dict, ">>");
			if (dend == SIZE_MAX)
				return fail("unterminated dictionary");
			o->dict_at = dict;
			o->dict_len = dend + 2 - dict;
		}
		size_t kw = find_bytes(in->data, o->body_start,
			end - o->body_start, "\nstream");
		if (kw != SIZE_MAX) {
			o->is_stream = true;
			size_t at = kw + strlen("\nstream");
			if (at < in->len && in->data[at] == '\r')
				at++;
			if (at >= in->len || in->data[at] != '\n')
				return fail("stream keyword not followed by "
					"a line feed");
			o->stream_at = at + 1;
			if (o->dict_len == 0)
				return fail("stream object without a dictionary");
			long slen = -1;
			if (!find_direct_int(in->data + o->dict_at,
				o->dict_len, "/Length", &slen, NULL, NULL) ||
				slen < 0)
				return fail("stream without a direct /Length; "
					"indirect lengths are unsupported");
			o->stream_len = (size_t)slen;
			if (o->stream_at + o->stream_len > in->len ||
				o->stream_at + o->stream_len > end)
				return fail("stream length runs past the input");
			/* endstream follows the data, with or without
			 * the usual line feed before it. */
			size_t tail = o->stream_at + o->stream_len;
			if (tail < in->len && in->data[tail] == '\r')
				tail++;
			if (tail < in->len && in->data[tail] == '\n')
				tail++;
			if (tail + 9 > in->len ||
				memcmp(in->data + tail, "endstream", 9) != 0)
				return fail("stream length does not end at "
					"endstream");
		}
		n_objects++;
		i = end + strlen("endobj");
	}
	return n_objects > 0 ? true : fail("no indirect objects found");
}

static struct pdf_object *find_object(long num)
{
	for (size_t i = 0; i < n_objects; i++) {
		if (objects[i].num == num)
			return &objects[i];
	}
	return NULL;
}

static const uint8_t *body_of(const struct buf *in,
	const struct pdf_object *o, size_t *len)
{
	*len = o->body_end - o->body_start;
	return in->data + o->body_start;
}

/* Run one GIO zlib conversion over a whole buffer, with a hard
 * decoded-size cap. Used for both FlateDecode directions. */
static bool zlib_convert(GConverter *conv, const uint8_t *src, size_t src_len,
	struct buf *out)
{
	uint8_t chunk[8192];
	size_t in_at = 0;
	for (;;) {
		gsize bread = 0, bwritten = 0;
		GConverterFlags flags = in_at >= src_len
			? G_CONVERTER_INPUT_AT_END : G_CONVERTER_NO_FLAGS;
		GError *gerr = NULL;
		GConverterResult res = g_converter_convert(conv,
			src + in_at, src_len - in_at, chunk, sizeof(chunk),
			flags, &bread, &bwritten, &gerr);
		if (gerr != NULL) {
			g_error_free(gerr);
			return fail("GIO zlib conversion failed");
		}
		in_at += bread;
		if (bwritten > 0) {
			if (out->len + bwritten > MAX_STREAM_BYTES)
				return fail("converted stream exceeds the "
					"experiment size cap");
			if (!buf_put(out, chunk, bwritten))
				return false;
		}
		if (res == G_CONVERTER_FINISHED)
			return true;
		if (res == G_CONVERTER_ERROR)
			return fail("GIO zlib conversion failed");
		if (bread == 0 && bwritten == 0)
			return fail("GIO zlib conversion made no progress");
	}
}

static bool stream_flate(const struct buf *in, struct pdf_object *o)
{
	if (o->dict_len == 0)
		return false;
	const uint8_t *dict = in->data + o->dict_at;
	if (!slice_has(dict, o->dict_len, "/Filter"))
		return false;
	if (!slice_has(dict, o->dict_len, "/FlateDecode") ||
		slice_has(dict, o->dict_len, "/Predictor") ||
		slice_has(dict, o->dict_len, "/DecodeParms"))
		return fail("unsupported stream filter or predictor");
	return true;
}

static bool decode_stream(const struct buf *in, struct pdf_object *o,
	struct buf *out)
{
	bool flate = stream_flate(in, o);
	if (errbuf[0] != '\0')
		return false;
	if (!flate)
		return buf_put(out, in->data + o->stream_at, o->stream_len);
	GZlibDecompressor *conv =
		g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_ZLIB);
	bool ok = zlib_convert(G_CONVERTER(conv),
		in->data + o->stream_at, o->stream_len, out);
	g_object_unref(conv);
	return ok;
}

static bool encode_stream(const struct buf *in, struct pdf_object *o,
	const struct buf *raw, struct buf *out)
{
	bool flate = stream_flate(in, o);
	if (errbuf[0] != '\0')
		return false;
	if (!flate)
		return buf_put(out, raw->data, raw->len);
	GZlibCompressor *conv =
		g_zlib_compressor_new(G_ZLIB_COMPRESSOR_FORMAT_ZLIB, G_MAXUINT);
	bool ok = zlib_convert(G_CONVERTER(conv), raw->data, raw->len, out);
	g_object_unref(conv);
	return ok;
}

/* Copy a dictionary slice with one direct integer replaced. */
static bool patched_dict(const uint8_t *dict, size_t dict_len,
	const char *key, size_t value, struct buf *out)
{
	long old = 0;
	size_t vs = 0, ve = 0;
	if (!find_direct_int(dict, dict_len, key, &old, &vs, &ve))
		return fail("dictionary key has no direct integer value");
	(void)old;
	if (!buf_put(out, dict, vs) || !buf_printf(out, "%zu", value))
		return false;
	return buf_put(out, dict + ve, dict_len - ve);
}

/* Serialize: header, every object (modified streams replaced,
 * everything else verbatim), then a fresh xref table and trailer
 * with recomputed offsets and /Size. */
static bool serialize(const struct buf *in,
	struct pdf_object *contents, const struct buf *contents_data,
	struct pdf_object *image, const struct buf *image_data,
	struct buf *out)
{
	if (in->len < 8 || memcmp(in->data, "%PDF-", 5) != 0)
		return fail("input does not start with a PDF header");
	size_t header_end = find_bytes(in->data, 0, in->len, "\n");
	if (header_end == SIZE_MAX)
		return fail("unterminated PDF header line");
	if (!buf_put(out, in->data, header_end + 1))
		return false;

	long max_num = 0;
	size_t offsets[MAX_OBJECTS + 1];
	memset(offsets, 0, sizeof(offsets));
	for (size_t i = 0; i < n_objects; i++) {
		struct pdf_object *o = &objects[i];
		if (o->num < 0 || o->num > MAX_OBJECTS)
			return fail("object number out of range");
		if (o->num > max_num)
			max_num = o->num;
		offsets[o->num] = out->len;
		char head[32];
		int hn = snprintf(head, sizeof(head), "%ld %ld obj\n",
			o->num, o->gen);
		if (hn < 0 || !buf_put(out, head, (size_t)hn))
			return fail("formatting object header failed");
		if (o == contents || o == image) {
			const struct buf *data =
				o == contents ? contents_data : image_data;
			struct buf dict = { 0 };
			bool ok = patched_dict(in->data + o->dict_at,
				o->dict_len, "/Length", data->len, &dict) &&
				buf_put(out, dict.data, dict.len) &&
				buf_puts(out, "\nstream\n") &&
				buf_put(out, data->data, data->len) &&
				buf_puts(out, "\nendstream\n");
			free(dict.data);
			if (!ok)
				return false;
		} else {
			size_t blen = 0;
			const uint8_t *body = body_of(in, o, &blen);
			if (!buf_put(out, body, blen))
				return false;
		}
		if (!buf_puts(out, "endobj\n"))
			return false;
	}

	/* Trailer dictionary from the input, /Size recomputed. */
	size_t tr_at = find_bytes(in->data, n_objects > 0 ?
		objects[n_objects - 1].body_end : 0,
		in->len - (n_objects > 0 ?
			objects[n_objects - 1].body_end : 0), "trailer");
	if (tr_at == SIZE_MAX)
		return fail("no trailer found in input");
	size_t dstart = find_bytes(in->data, tr_at, in->len - tr_at, "<<");
	if (dstart == SIZE_MAX)
		return fail("trailer dictionary not found");
	size_t dend = find_bytes(in->data, dstart, in->len - dstart, ">>");
	if (dend == SIZE_MAX)
		return fail("unterminated trailer dictionary");
	struct buf trailer = { 0 };
	if (!patched_dict(in->data + dstart, dend + 2 - dstart, "/Size",
		(size_t)max_num + 1, &trailer))
		return false;

	size_t xref_at = out->len;
	if (!buf_puts(out, "xref\n0 ") ||
		!buf_printf(out, "%zu\n", (size_t)max_num + 1) ||
		!buf_puts(out, "0000000000 65535 f \n"))
		return false;
	for (long num = 1; num <= max_num; num++) {
		if (offsets[num] == 0) {
			if (!buf_puts(out, "0000000000 65535 f \n"))
				return false;
		} else if (!buf_printf(out, "%010zu 00000 n \n",
			offsets[num])) {
			return false;
		}
	}
	bool ok = buf_puts(out, "trailer\n") &&
		buf_put(out, trailer.data, trailer.len) &&
		buf_puts(out, "\nstartxref\n") &&
		buf_printf(out, "%zu", xref_at) &&
		buf_puts(out, "\n%%EOF\n");
	free(trailer.data);
	return ok ? true : fail("serializing output failed");
}

/* Reopen the output through the document module and check the
 * controlled changes took effect. */
static bool verify_output(const char *path, long *green_pixels)
{
	char err[256];
	taos_document *doc = NULL;
	if (taos_document_open(path, NULL, &doc, err, sizeof(err)) !=
		TAOS_OPEN_OK)
		return fail("output does not reopen with Poppler");
	bool ok = taos_document_n_pages(doc) == 1;
	char *text = ok ? taos_document_page_text(doc, 0) : NULL;
	ok = ok && text != NULL &&
		strstr(text, "tam-taos rewritten") != NULL &&
		strstr(text, "tam-taos fixture") == NULL;
	free(text);
	struct taos_image img = { 0 };
	ok = ok && taos_document_render(doc, 0, 1.0, 0, &img, err,
		sizeof(err));
	long green = 0;
	if (ok && img.px != NULL) {
		for (int i = 0; i < img.w * img.h; i++) {
			uint32_t p = img.px[i];
			if (((p >> 8) & 0xffu) > 100 &&
				(p & 0xffu) < 80 &&
				((p >> 16) & 0xffu) < 80)
				green++;
		}
	}
	taos_image_free(&img);
	taos_document_free(doc);
	*green_pixels = green;
	return ok && green > 1000 ? true :
		fail("output text or image colour did not change as "
			"expected after reopening");
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		fprintf(stderr,
			"usage: writer-experiment INPUT.pdf OUTPUT.pdf\n");
		return 2;
	}
	struct buf in = { 0 }, contents_raw = { 0 }, contents_new = { 0 };
	struct buf contents_enc = { 0 }, image_raw = { 0 };
	struct buf image_enc = { 0 }, out = { 0 };
	bool ok = read_all(argv[1], &in);
	if (ok && slice_has(in.data, in.len, "/Encrypt"))
		ok = false;
	if (ok)
		ok = parse_objects(&in);
	if (!ok && errbuf[0] == '\0')
		fail("encrypted input is unsupported by the writer "
			"experiment");
	if (!ok) {
		fprintf(stderr, "writer-experiment: %s\n", errbuf);
		return 1;
	}
	if (slice_has(in.data, in.len, "/Type /XRef") ||
		slice_has(in.data, in.len, "/Type /ObjStm"))
	{
		fprintf(stderr, "writer-experiment: xref or object streams "
			"are unsupported by the experiment parser\n");
		return 1;
	}

	/* Page -> contents and image references. */
	struct pdf_object *page = NULL;
	for (size_t i = 0; i < n_objects; i++) {
		size_t blen = 0;
		const uint8_t *body = body_of(&in, &objects[i], &blen);
		if (slice_has(body, blen, "/Type /Page") &&
			!slice_has(body, blen, "/Type /Pages")) {
			page = &objects[i];
			break;
		}
	}
	long contents_num = -1, image_num = -1;
	size_t page_len = 0;
	const uint8_t *page_body = page != NULL ?
		body_of(&in, page, &page_len) : NULL;
	ok = page != NULL &&
		find_ref(page_body, page_len, "/Contents ", &contents_num) &&
		find_ref(page_body, page_len, IMAGE_NAME, &image_num);
	struct pdf_object *contents = ok ? find_object(contents_num) : NULL;
	struct pdf_object *image = ok ? find_object(image_num) : NULL;
	ok = contents != NULL && contents->is_stream &&
		image != NULL && image->is_stream;
	if (!ok) {
		fprintf(stderr, "writer-experiment: page, contents or image "
			"object not found as expected\n");
		return 1;
	}

	/* Text operator: exactly one occurrence of the literal. */
	ok = decode_stream(&in, contents, &contents_raw);
	size_t text_at = SIZE_MAX;
	if (ok) {
		size_t count = 0;
		for (size_t at = find_bytes(contents_raw.data, 0,
			contents_raw.len, OLD_TEXT); at != SIZE_MAX;
			at = find_bytes(contents_raw.data, at + 1,
				contents_raw.len - at - 1, OLD_TEXT)) {
			count++;
			text_at = at;
		}
		ok = count == 1;
		if (!ok)
			fail("expected exactly one text operand to replace");
	}
	if (ok)
		ok = buf_put(&contents_new, contents_raw.data, text_at) &&
			buf_puts(&contents_new, NEW_TEXT) &&
			buf_put(&contents_new,
				contents_raw.data + text_at + strlen(OLD_TEXT),
				contents_raw.len - text_at - strlen(OLD_TEXT));

	/* Image placement: exactly one "/Im1 Do" in the content. */
	if (ok) {
		size_t count = 0;
		for (size_t at = find_bytes(contents_raw.data, 0,
			contents_raw.len, IMAGE_NAME " Do");
			at != SIZE_MAX;
			at = find_bytes(contents_raw.data, at + 1,
				contents_raw.len - at - 1, IMAGE_NAME " Do"))
			count++;
		ok = count == 1;
		if (!ok)
			fail("expected exactly one image placement");
	}

	/* Image pixels: DeviceRGB, 8 bits, decoded length matches. */
	long width = 0, height = 0;
	const uint8_t *idict = in.data + image->dict_at;
	if (ok)
		ok = find_direct_int(idict, image->dict_len, "/Width",
				&width, NULL, NULL) &&
			find_direct_int(idict, image->dict_len, "/Height",
				&height, NULL, NULL) &&
			slice_has(idict, image->dict_len, "/DeviceRGB") &&
			slice_has(idict, image->dict_len,
				"/BitsPerComponent 8");
	if (!ok && errbuf[0] == '\0')
		fail("image is not the expected 8-bit DeviceRGB XObject");
	if (ok)
		ok = decode_stream(&in, image, &image_raw);
	if (ok && (width <= 0 || height <= 0 ||
		image_raw.len != (size_t)width * (size_t)height * 3u))
		ok = fail("decoded image size does not match its dimensions");
	if (ok) {
		for (size_t i = 0; i + 2 < image_raw.len; i += 3) {
			image_raw.data[i] = 0;
			image_raw.data[i + 1] = 180;
			image_raw.data[i + 2] = 0;
		}
	}

	ok = ok && encode_stream(&in, contents, &contents_new,
			&contents_enc) &&
		encode_stream(&in, image, &image_raw, &image_enc) &&
		serialize(&in, contents, &contents_enc, image, &image_enc,
			&out) &&
		write_all(argv[2], &out);
	if (!ok) {
		fprintf(stderr, "writer-experiment: %s\n",
			errbuf[0] != '\0' ? errbuf : "experiment failed");
		remove(argv[2]);
		return 1;
	}

	/* Input untouched, output reopens with the changes. */
	struct buf again = { 0 };
	long green = 0;
	ok = read_all(argv[1], &again) && again.len == in.len &&
		memcmp(again.data, in.data, in.len) == 0 &&
		verify_output(argv[2], &green);
	free(again.data);
	if (!ok) {
		fprintf(stderr, "writer-experiment: %s\n",
			errbuf[0] != '\0' ? errbuf : "verification failed");
		remove(argv[2]);
		return 1;
	}
	printf("writer-experiment: %zu objects, contents object %ld, "
		"image object %ld (%ldx%ld)\n",
		n_objects, contents->num, image->num, width, height);
	printf("writer-experiment: text replaced, image recoloured, "
		"input bytes unchanged, output reopens in Poppler "
		"(%ld green pixels)\n", green);
	free(in.data);
	free(contents_raw.data);
	free(contents_new.data);
	free(contents_enc.data);
	free(image_raw.data);
	free(image_enc.data);
	free(out.data);
	return 0;
}

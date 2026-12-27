/*
 *			GPAC - Multimedia Framework C SDK
 *
 *  This file is part of GPAC / H.264 (MPEG-4 AVC) decoder filter.
 *
 *  All the profiles of cameras and of editing: High 10, High 4:2:2, High 4:4:4,
 *  their intra versions, and interlaced pictures. The decoder is the one of
 *  FFmpeg's libavcodec, built alone. The common profiles have smaller decoders,
 *  edge264 and openh264, which come first; they refuse the rest, that is left to
 *  this one.
 *
 *  The pictures leave on 8 bits in 4:2:0, the only format that the video encoders
 *  take. A filter that wants them as they are coded, on 8 or 10 bits, 4:2:0, 4:2:2 or
 *  4:4:4, says so with the property PID_NATIVE on the pid that it sends: liblcevc
 *  does.
 */

#include <gpac/filters.h>
#include <gpac/constants.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavutil/log.h>
#include <libavutil/pixdesc.h>

#include "yuv_reduce.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#else
#define EMSCRIPTEN_KEEPALIVE
#endif

#define PID_NATIVE GF_4CC('N', 'A', 'T', 'V')

typedef struct
{
	GF_FilterPid *ipid, *opid;
	AVCodecContext *dec;
	AVPacket *pkt;
	AVFrame *frame;
	u32 width, height, pixfmt; /* of the output */
	Bool native;			   /* no reduction to 8 bits, 4:2:0 */
	Bool colour_known;		   /* the source gives it */
	Bool from_rgb;
	Bool flushed;
	u32 nb_bad;
} GF_FFH264Ctx;

static void ffh264_close(GF_FFH264Ctx *ctx)
{
	avcodec_free_context(&ctx->dec);
	av_packet_free(&ctx->pkt);
	av_frame_free(&ctx->frame);
}

static GF_Err ffh264_open(GF_FFH264Ctx *ctx, const GF_PropertyValue *config)
{
	const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
	ffh264_close(ctx);
	ctx->dec = codec ? avcodec_alloc_context3(codec) : NULL;
	ctx->pkt = av_packet_alloc();
	ctx->frame = av_frame_alloc();
	if (!ctx->dec || !ctx->pkt || !ctx->frame)
		return codec ? GF_OUT_OF_MEM : GF_NOT_SUPPORTED;
	ctx->dec->thread_count = 1;
	ctx->dec->pkt_timebase = (AVRational){1, 1};
	if (config && config->value.data.size)
	{
		ctx->dec->extradata = av_mallocz(config->value.data.size + AV_INPUT_BUFFER_PADDING_SIZE);
		if (!ctx->dec->extradata)
			return GF_OUT_OF_MEM;
		memcpy(ctx->dec->extradata, config->value.data.ptr, config->value.data.size);
		ctx->dec->extradata_size = (int)config->value.data.size;
	}
	return (avcodec_open2(ctx->dec, codec, NULL) < 0) ? GF_NON_COMPLIANT_BITSTREAM : GF_OK;
}

/* The format of the output: chroma as in YuvSource, wide above 8 bits. */
static u32 ffh264_pixfmt(const GF_FFH264Ctx *ctx, int chroma, Bool wide)
{
	if (!ctx->native)
		return GF_PIXEL_YUV;
	if (chroma < 2)
		return wide ? GF_PIXEL_YUV_10 : GF_PIXEL_YUV;
	if (chroma == 2)
		return wide ? GF_PIXEL_YUV422_10 : GF_PIXEL_YUV422;
	return wide ? GF_PIXEL_YUV444_10 : GF_PIXEL_YUV444;
}

static void ffh264_set_format(GF_FFH264Ctx *ctx, u32 width, u32 height, u32 pixfmt)
{
	const Bool wide = (pixfmt == GF_PIXEL_YUV_10) || (pixfmt == GF_PIXEL_YUV422_10) || (pixfmt == GF_PIXEL_YUV444_10);
	const Bool full = (pixfmt == GF_PIXEL_YUV444) || (pixfmt == GF_PIXEL_YUV444_10);
	const u32 stride = width * (wide ? 2 : 1);
	if ((width == ctx->width) && (height == ctx->height) && (pixfmt == ctx->pixfmt))
		return;
	ctx->width = width;
	ctx->height = height;
	ctx->pixfmt = pixfmt;
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_WIDTH, &PROP_UINT(width));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_HEIGHT, &PROP_UINT(height));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_PIXFMT, &PROP_UINT(pixfmt));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STRIDE, &PROP_UINT(stride));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STRIDE_UV, &PROP_UINT(full ? stride : (width + 1) / 2 * (wide ? 2 : 1)));
}

static GF_Err ffh264_configure_pid(GF_Filter *filter, GF_FilterPid *pid, Bool is_remove)
{
	GF_FFH264Ctx *ctx = (GF_FFH264Ctx *)gf_filter_get_udta(filter);
	const GF_PropertyValue *p, *w, *h;
	int chroma = 1;
	Bool wide = GF_FALSE;
	GF_Err e;

	if (is_remove)
	{
		if (ctx->opid)
			gf_filter_pid_remove(ctx->opid);
		ctx->opid = ctx->ipid = NULL;
		ffh264_close(ctx);
		return GF_OK;
	}
	if (!gf_filter_pid_check_caps(pid))
		return GF_NOT_SUPPORTED;
	w = gf_filter_pid_get_property(pid, GF_PROP_PID_WIDTH);
	h = gf_filter_pid_get_property(pid, GF_PROP_PID_HEIGHT);
	/* the graph is built on what the output says now */
	if (!w || !h || !w->value.uint || !h->value.uint)
		return GF_NOT_SUPPORTED;

	p = gf_filter_pid_get_property(pid, GF_PROP_PID_DECODER_CONFIG);
	e = ffh264_open(ctx, p);
	if (e)
		return e;
	ctx->ipid = pid;
	ctx->flushed = GF_FALSE;
	gf_filter_pid_set_framing_mode(pid, GF_TRUE);
	if (!ctx->opid)
		ctx->opid = gf_filter_pid_new(filter);
	if (!ctx->opid)
		return GF_OUT_OF_MEM;
	gf_filter_pid_copy_properties(ctx->opid, pid);
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_STREAM_TYPE, &PROP_UINT(GF_STREAM_VISUAL));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_CODECID, &PROP_UINT(GF_CODECID_RAW));
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_DECODER_CONFIG, NULL);
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_PROFILE_LEVEL, NULL);
	gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_BITRATE, NULL);
	ctx->native = gf_filter_pid_get_property(pid, PID_NATIVE) ? GF_TRUE : GF_FALSE;
	ctx->colour_known = gf_filter_pid_get_property(pid, GF_PROP_PID_COLR_MX) ? GF_TRUE : GF_FALSE;

	/* The profile tells enough for a first format, that the pictures correct. */
	if (p && (p->value.data.size > 1))
	{
		const u8 profile = p->value.data.ptr[1];
		chroma = (profile == 122) ? 2 : (profile == 244) ? 3 : 1;
		wide = (profile == 110) || (profile == 122);
	}
	ctx->width = 0;
	ffh264_set_format(ctx, w->value.uint, h->value.uint, ffh264_pixfmt(ctx, chroma, wide));
	return GF_OK;
}

/* Green, blue and red become Y'CbCr of BT.709, in the range of video. */
static void ffh264_from_rgb(const YuvSource *in, u8 *out)
{
	const u32 w = in->width, h = in->height, cw = (w + 1) / 2, ch = (h + 1) / 2;
	const Bool wide = in->depth[0] > 8;
	const int shift = in->depth[0] - 8;
	u32 x, y, i, k;
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
		{
			int v[3];
			for (i = 0; i < 3; i++)
			{
				const u8 *row = in->plane[i] + y * in->stride[i];
				v[i] = wide ? (row[2 * x] | (row[2 * x + 1] << 8)) >> shift : row[x];
			}
			out[y * w + x] = (u8)(((11966 * v[2] + 40254 * v[0] + 4064 * v[1] + 32768) >> 16) + 16);
		}
	out += (size_t)w * h;
	for (y = 0; y < ch; y++)
		for (x = 0; x < cw; x++)
		{
			int v[3] = {0, 0, 0};
			for (i = 0; i < 3; i++)
				for (k = 0; k < 4; k++)
				{
					const u32 px = (2 * x + 1 < w) ? 2 * x + (k & 1) : 2 * x, py = (2 * y + 1 < h) ? 2 * y + (k >> 1) : 2 * y;
					const u8 *row = in->plane[i] + py * in->stride[i];
					v[i] += wide ? (row[2 * px] | (row[2 * px + 1] << 8)) >> shift : row[px];
				}
			out[y * cw + x] = (u8)(((-6596 * v[2] - 22189 * v[0] + 28785 * v[1] + 131072) >> 18) + 128);
			out[(size_t)cw * ch + y * cw + x] = (u8)(((28785 * v[2] - 26145 * v[0] - 2640 * v[1] + 131072) >> 18) + 128);
		}
}

/* Copies a plane; above 8 bits the samples leave on 10. */
static u8 *put_plane(u8 *out, const u8 *row, size_t stride, u32 w, u32 h, int depth)
{
	u32 x, y;
	for (y = 0; y < h; y++, row += stride)
	{
		if ((depth == 8) || (depth == 10))
		{
			const u32 n = w * ((depth > 8) ? 2 : 1);
			memcpy(out, row, n);
			out += n;
			continue;
		}
		for (x = 0; x < w; x++, out += 2)
		{
			u32 v = row[2 * x] | ((u32)row[2 * x + 1] << 8);
			v = (depth > 10) ? v >> (depth - 10) : v << (10 - depth);
			out[0] = (u8)v;
			out[1] = (u8)(v >> 8);
		}
	}
	return out;
}

static GF_Err ffh264_send(GF_FFH264Ctx *ctx)
{
	const AVFrame *f = ctx->frame;
	const AVPixFmtDescriptor *d = av_pix_fmt_desc_get((enum AVPixelFormat)f->format);
	GF_FilterPacket *dst;
	YuvSource in;
	u32 w = (u32)f->width, h = (u32)f->height, size, cw, ch, x;
	Bool rgb, wide;
	u8 *out;
	int c;
	if (!d || !w || !h || (d->flags & AV_PIX_FMT_FLAG_BE) || !((d->flags & AV_PIX_FMT_FLAG_PLANAR) || (d->nb_components == 1)))
		return GF_NOT_SUPPORTED;
	memset(&in, 0, sizeof(in));
	rgb = (d->flags & AV_PIX_FMT_FLAG_RGB) ? GF_TRUE : GF_FALSE;
	in.width = w;
	in.height = h;
	in.chroma = (d->nb_components < 3) ? 0 : d->log2_chroma_h ? 1 : d->log2_chroma_w ? 2 : 3;
	in.interlaced = (f->flags & AV_FRAME_FLAG_INTERLACED) ? 1 : 0;
	for (c = 0; c < (in.chroma ? 3 : 1); c++)
	{
		if (f->linesize[c] <= 0)
			return GF_NOT_SUPPORTED;
		in.plane[c] = f->data[c];
		in.stride[c] = (size_t)f->linesize[c];
		in.depth[c] = d->comp[0].depth; /* of the three: H.264 may tell them apart, FFmpeg refuses it */
	}
	wide = in.depth[0] > 8;
	ffh264_set_format(ctx, w, h, rgb ? GF_PIXEL_YUV : ffh264_pixfmt(ctx, in.chroma, wide));
	if (rgb && !ctx->from_rgb)
	{
		ctx->from_rgb = GF_TRUE;
		gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_COLR_MX, &PROP_UINT(1));
		gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_COLR_RANGE, &PROP_BOOL(GF_FALSE));
	}
	else if (!rgb && !ctx->colour_known)
	{
		ctx->colour_known = GF_TRUE;
		if (f->colorspace != AVCOL_SPC_UNSPECIFIED)
			gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_COLR_MX, &PROP_UINT((u32)f->colorspace));
		if (f->color_range != AVCOL_RANGE_UNSPECIFIED)
			gf_filter_pid_set_property(ctx->opid, GF_PROP_PID_COLR_RANGE, &PROP_BOOL(f->color_range == AVCOL_RANGE_JPEG));
	}

	cw = (in.chroma == 3) ? w : (w + 1) / 2;
	ch = (in.chroma >= 2) ? h : (h + 1) / 2;
	if (rgb || !ctx->native)
		size = (u32)yuv_reduced_size(w, h);
	else
		size = (w * h + 2 * cw * ch) * (wide ? 2 : 1);
	dst = gf_filter_pck_new_alloc(ctx->opid, size, &out);
	if (!dst)
		return GF_OUT_OF_MEM;
	if (rgb)
		ffh264_from_rgb(&in, out);
	else if (!ctx->native)
		yuv_reduce(&in, out);
	else
	{
		out = put_plane(out, in.plane[0], in.stride[0], w, h, in.depth[0]);
		for (c = 1; c < 3; c++)
		{
			if (in.chroma)
				out = put_plane(out, in.plane[c], in.stride[c], cw, ch, in.depth[c]);
			else
				for (x = 0; x < cw * ch; x++)
				{
					if (wide)
						*out++ = 0;
					*out++ = wide ? 2 : 128;
				}
		}
	}
	if (f->pts != AV_NOPTS_VALUE)
	{
		gf_filter_pck_set_cts(dst, (u64)f->pts);
		gf_filter_pck_set_dts(dst, (u64)f->pts);
	}
	if (f->duration > 0)
		gf_filter_pck_set_duration(dst, (u32)f->duration);
	if (in.interlaced)
		gf_filter_pck_set_interlaced(dst, (f->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST) ? 1 : 2);
	gf_filter_pck_set_sap(dst, GF_FILTER_SAP_1);
	return gf_filter_pck_send(dst);
}

/* Every picture that is ready. */
static GF_Err ffh264_receive(GF_FFH264Ctx *ctx)
{
	GF_Err e = GF_OK;
	while (!e && (avcodec_receive_frame(ctx->dec, ctx->frame) >= 0))
	{
		e = ffh264_send(ctx);
		av_frame_unref(ctx->frame);
	}
	return e;
}

static GF_Err ffh264_process(GF_Filter *filter)
{
	GF_FFH264Ctx *ctx = (GF_FFH264Ctx *)gf_filter_get_udta(filter);
	GF_FilterPacket *pck;
	const u8 *data;
	u32 size;
	GF_Err e;
	int r;

	if (!ctx->ipid || !ctx->dec)
		return GF_OK;
	pck = gf_filter_pid_get_packet(ctx->ipid);
	if (!pck)
	{
		if (!gf_filter_pid_is_eos(ctx->ipid))
			return GF_OK;
		if (!ctx->flushed)
		{
			ctx->flushed = GF_TRUE;
			avcodec_send_packet(ctx->dec, NULL);
			ffh264_receive(ctx);
			/* ready for another sequence, after a seek */
			avcodec_flush_buffers(ctx->dec);
			if (ctx->nb_bad)
				GF_LOG(GF_LOG_WARNING, GF_LOG_CODEC, ("[FFH264Dec] %u damaged pictures\n", ctx->nb_bad));
			ctx->nb_bad = 0;
		}
		gf_filter_pid_set_eos(ctx->opid);
		return GF_EOS;
	}
	ctx->flushed = GF_FALSE;
	data = gf_filter_pck_get_data(pck, &size);
	if (!data || !size)
	{
		gf_filter_pid_drop_packet(ctx->ipid);
		return GF_OK;
	}
	if (av_new_packet(ctx->pkt, (int)size) < 0)
		return GF_OUT_OF_MEM;
	memcpy(ctx->pkt->data, data, size);
	ctx->pkt->pts = (gf_filter_pck_get_cts(pck) == GF_FILTER_NO_TS) ? AV_NOPTS_VALUE : (int64_t)gf_filter_pck_get_cts(pck);
	ctx->pkt->duration = gf_filter_pck_get_duration(pck);
	gf_filter_pid_drop_packet(ctx->ipid);
	/* the pictures are all taken after each packet: the decoder is never full */
	r = avcodec_send_packet(ctx->dec, ctx->pkt);
	av_packet_unref(ctx->pkt);
	if (r < 0)
		ctx->nb_bad++;
	e = ffh264_receive(ctx);
	return e;
}

static GF_Err ffh264_initialize(GF_Filter *filter)
{
	av_log_set_level(AV_LOG_QUIET);
	return GF_OK;
}

static void ffh264_finalize(GF_Filter *filter)
{
	ffh264_close((GF_FFH264Ctx *)gf_filter_get_udta(filter));
}

static const GF_FilterCapability FFH264Caps[] = {
	CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_VISUAL),
	CAP_UINT(GF_CAPS_INPUT, GF_PROP_PID_CODECID, GF_CODECID_AVC),
	CAP_BOOL(GF_CAPS_INPUT_EXCLUDED, GF_PROP_PID_UNFRAMED, GF_TRUE),
	CAP_BOOL(GF_CAPS_INPUT_EXCLUDED, GF_PROP_PID_TILE_BASE, GF_TRUE),
	CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_STREAM_TYPE, GF_STREAM_VISUAL),
	CAP_UINT(GF_CAPS_OUTPUT, GF_PROP_PID_CODECID, GF_CODECID_RAW),
};

GF_FilterRegister FFH264Register = {
	.name = "ffh264dec",
	GF_FS_SET_DESCRIPTION("H.264 decoder, all profiles")
	GF_FS_SET_HELP("This filter decodes H.264 (MPEG-4 AVC) with the decoder of FFmpeg: 4:2:0, 4:2:2 and 4:4:4, 8 to 14 bits, progressive or interlaced. They leave in YUV 4:2:0, 8 bits.")
	.private_size = sizeof(GF_FFH264Ctx),
	/* after the smaller decoders of the common profiles */
	.priority = 2,
	SETCAPS(FFH264Caps),
	.initialize = ffh264_initialize,
	.finalize = ffh264_finalize,
	.configure_pid = ffh264_configure_pid,
	.process = ffh264_process,
};

const GF_FilterRegister *EMSCRIPTEN_KEEPALIVE ffh264dec_register(GF_FilterSession *session)
{
	return &FFH264Register;
}

#include "filter_register.h"
__attribute__((constructor))
void register_ffh264dec(void) {
	gf_filter_auto_register("ffh264dec", ffh264dec_register);
}

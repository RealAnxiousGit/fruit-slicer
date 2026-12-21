// Desktop-exclusive (Windows & Linux) self-contained image I/O for Photo Editor & Gallery.
// Zero external image library dependencies: works identically on Linux GCC and MinGW Windows.
#include "photo_io.h"
#include "port.h"

#if PORT_GALLERY
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <queue>
#include <string>

#include "gfx_sdl.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#include "../source/tinfl.inc"

namespace photo_io {

// ---------------------------------------------------------------- shared utilities
static inline uint8_t clampU8(int v) { return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v)); }
static inline uint16_t clampU16(int v) { return (uint16_t)(v < 0 ? 0 : (v > 65535 ? 65535 : v)); }

static void putU32BE(std::vector<uint8_t>& out, uint32_t v) {
	out.push_back((uint8_t)((v >> 24) & 0xFF));
	out.push_back((uint8_t)((v >> 16) & 0xFF));
	out.push_back((uint8_t)((v >> 8) & 0xFF));
	out.push_back((uint8_t)(v & 0xFF));
}
static void putU32LE(std::vector<uint8_t>& out, uint32_t v) {
	out.push_back((uint8_t)(v & 0xFF));
	out.push_back((uint8_t)((v >> 8) & 0xFF));
	out.push_back((uint8_t)((v >> 16) & 0xFF));
	out.push_back((uint8_t)((v >> 24) & 0xFF));
}
static uint32_t getU32BE(const uint8_t* p) {
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static uint32_t getU32LE(const uint8_t* p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t getU16BE(const uint8_t* p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }

static bool readAllBytes(const char* path, std::vector<uint8_t>* out) {
	FILE* f = fopen(path, "rb");
	if (!f) return false;
	fseek(f, 0, SEEK_END);
	const long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz <= 0 || sz > 256 * 1024 * 1024) {
		fclose(f);
		return false;
	}
	out->resize((size_t)sz);
	const size_t got = fread(out->data(), 1, (size_t)sz, f);
	fclose(f);
	return got == (size_t)sz;
}

static bool writeAllBytes(const char* path, const std::vector<uint8_t>& data) {
	FILE* f = fopen(path, "wb");
	if (!f) return false;
	const size_t wrote = data.empty() ? 0 : fwrite(data.data(), 1, data.size(), f);
	fclose(f);
	return wrote == data.size();
}

const char* formatExt(ExportFormat fmt) {
	switch (fmt) {
		case FMT_JPEG: return ".jpg";
		case FMT_WEBP: return ".webp";
		default: return ".png";
	}
}

ImageRGBA16 resizeBilinear(const ImageRGBA16& src, int dstW, int dstH) {
	ImageRGBA16 dst;
	if (src.w <= 0 || src.h <= 0 || src.px.empty()) return dst;
	if (dstW <= 0) dstW = src.w;
	if (dstH <= 0) dstH = src.h;
	if (dstW == src.w && dstH == src.h) return src;
	dst.w = dstW;
	dst.h = dstH;
	dst.px.resize((size_t)dstW * (size_t)dstH * 4);
	const float sx = (float)src.w / (float)dstW;
	const float sy = (float)src.h / (float)dstH;
	for (int y = 0; y < dstH; y++) {
		const float fy = (y + 0.5f) * sy - 0.5f;
		const int y0 = std::max(0, std::min(src.h - 1, (int)std::floor(fy)));
		const int y1 = std::max(0, std::min(src.h - 1, y0 + 1));
		const float ty = std::max(0.0f, std::min(1.0f, fy - y0));
		for (int x = 0; x < dstW; x++) {
			const float fx = (x + 0.5f) * sx - 0.5f;
			const int x0 = std::max(0, std::min(src.w - 1, (int)std::floor(fx)));
			const int x1 = std::max(0, std::min(src.w - 1, x0 + 1));
			const float tx = std::max(0.0f, std::min(1.0f, fx - x0));
			const size_t i00 = ((size_t)y0 * src.w + x0) * 4;
			const size_t i10 = ((size_t)y0 * src.w + x1) * 4;
			const size_t i01 = ((size_t)y1 * src.w + x0) * 4;
			const size_t i11 = ((size_t)y1 * src.w + x1) * 4;
			const size_t o = ((size_t)y * dstW + x) * 4;
			for (int c = 0; c < 4; c++) {
				const float top = src.px[i00 + c] + (src.px[i10 + c] - src.px[i00 + c]) * tx;
				const float bot = src.px[i01 + c] + (src.px[i11 + c] - src.px[i01 + c]) * tx;
				dst.px[o + c] = clampU16((int)std::lround(top + (bot - top) * ty));
			}
		}
	}
	return dst;
}

// ---------------------------------------------------------------- CRC32 / Adler32 / Deflate
static uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len) {
	static uint32_t tbl[256];
	static bool ready = false;
	if (!ready) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
			tbl[i] = c;
		}
		ready = true;
	}
	for (size_t i = 0; i < len; i++) crc = tbl[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
	return crc;
}

static uint32_t adler32(const uint8_t* data, size_t len) {
	uint32_t s1 = 1, s2 = 0;
	for (size_t i = 0; i < len; i++) {
		s1 = (s1 + data[i]) % 65521u;
		s2 = (s2 + s1) % 65521u;
	}
	return (s2 << 16) | s1;
}

struct BitWriterLSB {
	std::vector<uint8_t>& out;
	uint64_t buf = 0;
	int cnt = 0;
	void write(uint32_t val, int bits) {
		buf |= ((uint64_t)val & ((1ull << bits) - 1ull)) << cnt;
		cnt += bits;
		while (cnt >= 8) {
			out.push_back((uint8_t)(buf & 0xFF));
			buf >>= 8;
			cnt -= 8;
		}
	}
	void writeRev(uint32_t val, int bits) {
		uint32_t r = 0;
		for (int i = 0; i < bits; i++) r = (r << 1) | ((val >> i) & 1u);
		write(r, bits);
	}
	void flush() {
		if (cnt > 0) {
			out.push_back((uint8_t)(buf & 0xFF));
			buf = 0;
			cnt = 0;
		}
	}
};

static void emitFixedLit(BitWriterLSB& bw, int sym) {
	if (sym <= 143) bw.writeRev((uint32_t)(0x30 + sym), 8);
	else if (sym <= 255) bw.writeRev((uint32_t)(0x190 + (sym - 144)), 9);
	else if (sym <= 279) bw.writeRev((uint32_t)(sym - 256), 7);
	else bw.writeRev((uint32_t)(0xC0 + (sym - 280)), 8);
}

static void emitFixedMatch(BitWriterLSB& bw, int len, int dist) {
	static const uint16_t kLenBase[29] = {
		3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
	};
	static const uint8_t kLenExtra[29] = {
		0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
	};
	static const uint16_t kDistBase[30] = {
		1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
		1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
	};
	static const uint8_t kDistExtra[30] = {
		0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
	};
	int li = 28;
	for (int i = 0; i < 28; i++) {
		if (len < kLenBase[i + 1]) { li = i; break; }
	}
	emitFixedLit(bw, 257 + li);
	if (kLenExtra[li]) bw.write((uint32_t)(len - kLenBase[li]), kLenExtra[li]);
	int di = 29;
	for (int i = 0; i < 29; i++) {
		if (dist < kDistBase[i + 1]) { di = i; break; }
	}
	bw.writeRev((uint32_t)di, 5);
	if (kDistExtra[di]) bw.write((uint32_t)(dist - kDistBase[di]), kDistExtra[di]);
}

static void zlibCompress(const uint8_t* data, size_t len, int level, std::vector<uint8_t>* out) {
	out->push_back(0x78);
	out->push_back(level <= 0 ? 0x01 : (level >= 70 ? 0xDA : 0x9C));
	if (level <= 0 || len < 16) {
		size_t pos = 0;
		while (pos < len || pos == 0) {
			const size_t blk = std::min((size_t)65535, len - pos);
			const bool last = (pos + blk >= len);
			out->push_back(last ? 1 : 0);
			out->push_back((uint8_t)(blk & 0xFF));
			out->push_back((uint8_t)((blk >> 8) & 0xFF));
			const uint16_t nb = (uint16_t)(~blk);
			out->push_back((uint8_t)(nb & 0xFF));
			out->push_back((uint8_t)((nb >> 8) & 0xFF));
			if (blk > 0) out->insert(out->end(), data + pos, data + pos + blk);
			pos += blk;
			if (len == 0) break;
		}
	} else {
		// Fixed-Huffman LZ77 with hash chain depth scaled by compression level (1..100).
		const int maxChain = 1 + (level * 14) / 100;
		static constexpr int kHashBits = 15;
		static constexpr int kHashSize = 1 << kHashBits;
		static constexpr int kWinSize = 32768;
		std::vector<int> head(kHashSize, -1);
		std::vector<int> prev(kWinSize, -1);
		BitWriterLSB bw{*out};
		bw.write(1, 1);  // BFINAL = 1
		bw.write(1, 2);  // BTYPE = 01 (fixed Huffman)
		auto hash3 = [&](size_t p) -> int {
			return (int)((((uint32_t)data[p] << 10) ^ ((uint32_t)data[p + 1] << 5) ^ data[p + 2]) & (kHashSize - 1));
		};
		size_t p = 0;
		while (p < len) {
			int bestLen = 0, bestDist = 0;
			if (p + 3 <= len) {
				const int h = hash3(p);
				int cur = head[h];
				prev[p & (kWinSize - 1)] = cur;
				head[h] = (int)p;
				int tries = maxChain;
				while (cur >= 0 && (int)p - cur <= kWinSize && tries-- > 0) {
					const int dist = (int)p - cur;
					const size_t maxL = std::min((size_t)258, len - p);
					size_t l = 0;
					while (l < maxL && data[cur + l] == data[p + l]) l++;
					if ((int)l > bestLen) {
						bestLen = (int)l;
						bestDist = dist;
						if (bestLen >= 64) break;
					}
					cur = prev[cur & (kWinSize - 1)];
				}
			}
			if (bestLen >= 3) {
				emitFixedMatch(bw, bestLen, bestDist);
				for (int k = 1; k < bestLen; k++) {
					const size_t q = p + (size_t)k;
					if (q + 3 <= len) {
						const int h = hash3(q);
						prev[q & (kWinSize - 1)] = head[h];
						head[h] = (int)q;
					}
				}
				p += (size_t)bestLen;
			} else {
				emitFixedLit(bw, data[p++]);
			}
		}
		emitFixedLit(bw, 256);
		bw.flush();
	}
	putU32BE(*out, adler32(data, len));
}

// ---------------------------------------------------------------- PNG encoder & decoder
static void putPngChunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* data, size_t len) {
	putU32BE(out, (uint32_t)len);
	const size_t crcStart = out.size();
	out.insert(out.end(), (const uint8_t*)type, (const uint8_t*)type + 4);
	if (len > 0 && data) out.insert(out.end(), data, data + len);
	const uint32_t crc = crc32Update(0xFFFFFFFFu, out.data() + crcStart, 4 + len) ^ 0xFFFFFFFFu;
	putU32BE(out, crc);
}

static uint8_t paeth(uint8_t a, uint8_t b, uint8_t c) {
	const int p = (int)a + (int)b - (int)c;
	const int pa = std::abs(p - (int)a);
	const int pb = std::abs(p - (int)b);
	const int pc = std::abs(p - (int)c);
	if (pa <= pb && pa <= pc) return a;
	if (pb <= pc) return b;
	return c;
}

static bool encodePNG(const ImageRGBA16& img, bool hdr16, int compression, std::vector<uint8_t>* out) {
	if (img.w <= 0 || img.h <= 0) return false;
	out->clear();
	const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
	out->insert(out->end(), sig, sig + 8);
	uint8_t ihdr[13] = {};
	ihdr[0] = (uint8_t)((img.w >> 24) & 0xFF);
	ihdr[1] = (uint8_t)((img.w >> 16) & 0xFF);
	ihdr[2] = (uint8_t)((img.w >> 8) & 0xFF);
	ihdr[3] = (uint8_t)(img.w & 0xFF);
	ihdr[4] = (uint8_t)((img.h >> 24) & 0xFF);
	ihdr[5] = (uint8_t)((img.h >> 16) & 0xFF);
	ihdr[6] = (uint8_t)((img.h >> 8) & 0xFF);
	ihdr[7] = (uint8_t)(img.h & 0xFF);
	ihdr[8] = hdr16 ? 16 : 8;
	ihdr[9] = 6;  // RGBA
	putPngChunk(*out, "IHDR", ihdr, 13);
	if (hdr16) {
		// BT.2020 primaries (9), PQ/ST 2084 transfer (16), identity matrix (0), full range (1).
		const uint8_t cicp[4] = {9, 16, 0, 1};
		putPngChunk(*out, "cICP", cicp, 4);
	}
	const int bpp = hdr16 ? 8 : 4;
	const size_t stride = (size_t)img.w * (size_t)bpp;
	std::vector<uint8_t> raw((stride + 1) * (size_t)img.h);
	std::vector<uint8_t> curRow(stride), prevRow(stride, 0), tmpRow(stride);
	const bool useFilter = compression > 0;
	for (int y = 0; y < img.h; y++) {
		const uint16_t* src = img.px.data() + (size_t)y * img.w * 4;
		if (hdr16) {
			for (int x = 0; x < img.w; x++) {
				for (int c = 0; c < 4; c++) {
					const uint16_t v = src[x * 4 + c];
					curRow[x * 8 + c * 2] = (uint8_t)(v >> 8);
					curRow[x * 8 + c * 2 + 1] = (uint8_t)(v & 0xFF);
				}
			}
		} else {
			for (int x = 0; x < img.w; x++) {
				for (int c = 0; c < 4; c++) curRow[x * 4 + c] = (uint8_t)((src[x * 4 + c] + 128) / 257);
			}
		}
		uint8_t* dst = raw.data() + (size_t)y * (stride + 1);
		if (!useFilter) {
			dst[0] = 0;
			memcpy(dst + 1, curRow.data(), stride);
		} else {
			int bestF = 0;
			unsigned long long bestSum = ~0ull;
			const int maxF = compression >= 50 ? 4 : 1;
			for (int f = 0; f <= maxF; f++) {
				unsigned long long sum = 0;
				for (size_t i = 0; i < stride; i++) {
					const uint8_t a = i >= (size_t)bpp ? curRow[i - bpp] : 0;
					const uint8_t b = prevRow[i];
					const uint8_t c = i >= (size_t)bpp ? prevRow[i - bpp] : 0;
					uint8_t pred = 0;
					if (f == 1) pred = a;
					else if (f == 2) pred = b;
					else if (f == 3) pred = (uint8_t)(((int)a + (int)b) >> 1);
					else if (f == 4) pred = paeth(a, b, c);
					const uint8_t d = (uint8_t)(curRow[i] - pred);
					tmpRow[i] = d;
					sum += (unsigned long long)(d < 128 ? d : 256 - d);
				}
				if (sum < bestSum) {
					bestSum = sum;
					bestF = f;
					memcpy(dst + 1, tmpRow.data(), stride);
				}
			}
			dst[0] = (uint8_t)bestF;
			prevRow.swap(curRow);
		}
	}
	std::vector<uint8_t> zdata;
	zlibCompress(raw.data(), raw.size(), compression, &zdata);
	putPngChunk(*out, "IDAT", zdata.data(), zdata.size());
	putPngChunk(*out, "IEND", nullptr, 0);
	return true;
}

static bool decodePNG16or8(const std::vector<uint8_t>& buf, ImageRGBA16* out) {
	if (buf.size() < 33) return false;
	const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
	if (memcmp(buf.data(), sig, 8) != 0) return false;
	int w = 0, h = 0, bitDepth = 0, colorType = 0, interlace = 0;
	std::vector<uint8_t> idat;
	size_t pos = 8;
	while (pos + 12 <= buf.size()) {
		const uint32_t clen = getU32BE(buf.data() + pos);
		const char* ctype = (const char*)(buf.data() + pos + 4);
		const uint8_t* cdata = buf.data() + pos + 8;
		if (pos + 12 + clen > buf.size()) return false;
		if (memcmp(ctype, "IHDR", 4) == 0 && clen == 13) {
			w = (int)getU32BE(cdata);
			h = (int)getU32BE(cdata + 4);
			bitDepth = cdata[8];
			colorType = cdata[9];
			interlace = cdata[12];
		} else if (memcmp(ctype, "IDAT", 4) == 0) {
			idat.insert(idat.end(), cdata, cdata + clen);
		} else if (memcmp(ctype, "IEND", 4) == 0) {
			break;
		}
		pos += 12 + clen;
	}
	if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || interlace != 0) return false;
	if (bitDepth != 8 && bitDepth != 16) return false;
	if (colorType != 2 && colorType != 6) return false;
	if (idat.size() < 6) return false;
	const int ch = (colorType == 6) ? 4 : 3;
	const int bpp = ch * (bitDepth / 8);
	const size_t stride = (size_t)w * (size_t)bpp;
	std::vector<uint8_t> raw((stride + 1) * (size_t)h);
	if (!tinfl::inflateRaw(idat.data() + 2, idat.size() - 6, raw.data(), raw.size())) return false;
	std::vector<uint8_t> prev(stride, 0), cur(stride);
	out->w = w;
	out->h = h;
	out->px.resize((size_t)w * (size_t)h * 4);
	for (int y = 0; y < h; y++) {
		const uint8_t* src = raw.data() + (size_t)y * (stride + 1);
		const uint8_t ft = src[0];
		for (size_t i = 0; i < stride; i++) {
			const uint8_t x = src[1 + i];
			const uint8_t a = i >= (size_t)bpp ? cur[i - bpp] : 0;
			const uint8_t b = prev[i];
			const uint8_t c = i >= (size_t)bpp ? prev[i - bpp] : 0;
			if (ft == 0) cur[i] = x;
			else if (ft == 1) cur[i] = (uint8_t)(x + a);
			else if (ft == 2) cur[i] = (uint8_t)(x + b);
			else if (ft == 3) cur[i] = (uint8_t)(x + (((int)a + (int)b) >> 1));
			else if (ft == 4) cur[i] = (uint8_t)(x + paeth(a, b, c));
			else return false;
		}
		uint16_t* dst = out->px.data() + (size_t)y * w * 4;
		if (bitDepth == 16) {
			for (int x = 0; x < w; x++) {
				for (int c = 0; c < ch; c++) {
					const size_t idx = (size_t)x * bpp + c * 2;
					dst[x * 4 + c] = (uint16_t)(((uint16_t)cur[idx] << 8) | cur[idx + 1]);
				}
				if (ch == 3) dst[x * 4 + 3] = 65535;
			}
		} else {
			for (int x = 0; x < w; x++) {
				for (int c = 0; c < ch; c++) dst[x * 4 + c] = (uint16_t)cur[x * ch + c] * 257u;
				if (ch == 3) dst[x * 4 + 3] = 65535;
			}
		}
		prev.swap(cur);
	}
	return true;
}

// ---------------------------------------------------------------- Baseline JPEG encoder & decoder
static const uint8_t kJpegZigzag[64] = {
	 0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
	12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};
static const uint8_t kStdLumQ[64] = {
	16,11,10,16,24,40,51,61, 12,12,14,19,26,58,60,55, 14,13,16,24,40,57,69,56, 14,17,22,29,51,87,80,62,
	18,22,37,56,68,109,103,77, 24,35,55,64,81,104,113,92, 49,64,78,87,103,121,120,101, 72,92,95,98,112,100,103,99
};
static const uint8_t kStdChrQ[64] = {
	17,18,24,47,99,99,99,99, 18,21,26,66,99,99,99,99, 24,26,56,99,99,99,99,99, 47,66,99,99,99,99,99,99,
	99,99,99,99,99,99,99,99, 99,99,99,99,99,99,99,99, 99,99,99,99,99,99,99,99, 99,99,99,99,99,99,99,99
};
static const uint8_t kDcLumBits[17] = {0,0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0};
static const uint8_t kDcLumVals[12] = {0,1,2,3,4,5,6,7,8,9,10,11};
static const uint8_t kDcChrBits[17] = {0,0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0};
static const uint8_t kDcChrVals[12] = {0,1,2,3,4,5,6,7,8,9,10,11};
static const uint8_t kAcLumBits[17] = {0,0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,0x7d};
static const uint8_t kAcLumVals[162] = {
	0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
	0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
	0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
	0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
	0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
	0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
	0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
	0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
	0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
	0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa
};
static const uint8_t kAcChrBits[17] = {0,0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,0x77};
static const uint8_t kAcChrVals[162] = {
	0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
	0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,
	0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
	0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,
	0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,
	0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
	0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,
	0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,
	0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
	0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa
};

struct JpgCode { uint16_t code; uint8_t len; };
static void buildJpgHuff(const uint8_t bits[17], const uint8_t* vals, JpgCode out[256]) {
	memset(out, 0, sizeof(JpgCode) * 256);
	uint16_t code = 0;
	int p = 0;
	for (int l = 1; l <= 16; l++) {
		for (int i = 0; i < bits[l]; i++) {
			out[vals[p++]] = {code++, (uint8_t)l};
		}
		code <<= 1;
	}
}

struct JpgBW {
	std::vector<uint8_t>& out;
	uint32_t buf = 0;
	int cnt = 0;
	void put(uint32_t val, int bits) {
		buf = (buf << bits) | (val & ((1u << bits) - 1u));
		cnt += bits;
		while (cnt >= 8) {
			const uint8_t b = (uint8_t)((buf >> (cnt - 8)) & 0xFF);
			out.push_back(b);
			if (b == 0xFF) out.push_back(0x00);
			cnt -= 8;
		}
	}
	void flush() {
		if (cnt > 0) {
			put((1u << (8 - cnt)) - 1u, 8 - cnt);
		}
	}
};

static int jpgCat(int v) {
	if (v == 0) return 0;
	int a = v < 0 ? -v : v;
	int b = 0;
	while (a > 0) { b++; a >>= 1; }
	return b;
}

static void jpgDct8x8(const float in[64], const uint8_t q[64], int out[64]) {
	static float cosTbl[8][8];
	static bool init = false;
	if (!init) {
		const float pi = 3.14159265358979f;
		for (int u = 0; u < 8; u++)
			for (int x = 0; x < 8; x++)
				cosTbl[u][x] = std::cos(((2.0f * x + 1.0f) * u * pi) / 16.0f);
		init = true;
	}
	float tmp[64];
	for (int y = 0; y < 8; y++) {
		for (int u = 0; u < 8; u++) {
			float s = 0.0f;
			for (int x = 0; x < 8; x++) s += in[y * 8 + x] * cosTbl[u][x];
			tmp[y * 8 + u] = s * (u == 0 ? 0.35355339f : 0.5f);
		}
	}
	for (int u = 0; u < 8; u++) {
		for (int v = 0; v < 8; v++) {
			float s = 0.0f;
			for (int y = 0; y < 8; y++) s += tmp[y * 8 + u] * cosTbl[v][y];
			const float coeff = s * (v == 0 ? 0.35355339f : 0.5f);
			const int zi = v * 8 + u;
			out[zi] = (int)std::lround(coeff / (float)q[zi]);
		}
	}
}

static bool encodeJPEG(const ImageRGBA16& img, int compression, std::vector<uint8_t>* out) {
	if (img.w <= 0 || img.h <= 0) return false;
	out->clear();
	const int quality = std::max(15, std::min(96, 96 - (compression * 76) / 100));
	const int scale = quality < 50 ? (5000 / quality) : (200 - quality * 2);
	uint8_t qLum[64], qChr[64];
	for (int i = 0; i < 64; i++) {
		qLum[i] = (uint8_t)std::max(1, std::min(255, ((int)kStdLumQ[i] * scale + 50) / 100));
		qChr[i] = (uint8_t)std::max(1, std::min(255, ((int)kStdChrQ[i] * scale + 50) / 100));
	}
	auto emitMarker = [&](uint8_t m) { out->push_back(0xFF); out->push_back(m); };
	auto emitU16 = [&](uint16_t v) { out->push_back((uint8_t)(v >> 8)); out->push_back((uint8_t)(v & 0xFF)); };
	emitMarker(0xD8);  // SOI
	emitMarker(0xE0); emitU16(16);
	const uint8_t jfif[14] = {'J','F','I','F',0, 1,1, 0, 0,1, 0,1, 0,0};
	out->insert(out->end(), jfif, jfif + 14);
	// DQT
	emitMarker(0xDB); emitU16(67); out->push_back(0);
	for (int i = 0; i < 64; i++) out->push_back(qLum[kJpegZigzag[i]]);
	emitMarker(0xDB); emitU16(67); out->push_back(1);
	for (int i = 0; i < 64; i++) out->push_back(qChr[kJpegZigzag[i]]);
	// SOF0 (4:4:4)
	emitMarker(0xC0); emitU16(17); out->push_back(8);
	emitU16((uint16_t)img.h); emitU16((uint16_t)img.w); out->push_back(3);
	out->push_back(1); out->push_back(0x11); out->push_back(0);
	out->push_back(2); out->push_back(0x11); out->push_back(1);
	out->push_back(3); out->push_back(0x11); out->push_back(1);
	// DHT
	auto emitDht = [&](uint8_t id, const uint8_t bits[17], const uint8_t* vals, int nVals) {
		emitMarker(0xC4); emitU16((uint16_t)(2 + 1 + 16 + nVals)); out->push_back(id);
		out->insert(out->end(), bits + 1, bits + 17);
		out->insert(out->end(), vals, vals + nVals);
	};
	emitDht(0x00, kDcLumBits, kDcLumVals, 12);
	emitDht(0x10, kAcLumBits, kAcLumVals, 162);
	emitDht(0x01, kDcChrBits, kDcChrVals, 12);
	emitDht(0x11, kAcChrBits, kAcChrVals, 162);
	// SOS
	emitMarker(0xDA); emitU16(12); out->push_back(3);
	out->push_back(1); out->push_back(0x00);
	out->push_back(2); out->push_back(0x11);
	out->push_back(3); out->push_back(0x11);
	out->push_back(0); out->push_back(63); out->push_back(0);

	JpgCode dcL[256], acL[256], dcC[256], acC[256];
	buildJpgHuff(kDcLumBits, kDcLumVals, dcL);
	buildJpgHuff(kAcLumBits, kAcLumVals, acL);
	buildJpgHuff(kDcChrBits, kDcChrVals, dcC);
	buildJpgHuff(kAcChrBits, kAcChrVals, acC);

	JpgBW bw{*out};
	int prevDc[3] = {0, 0, 0};
	auto encodeBlk = [&](const int coef[64], int& dcPrev, const JpgCode dcT[256], const JpgCode acT[256]) {
		const int diff = coef[0] - dcPrev;
		dcPrev = coef[0];
		const int dcat = jpgCat(diff);
		bw.put(dcT[dcat].code, dcT[dcat].len);
		if (dcat > 0) bw.put((uint32_t)(diff < 0 ? diff + (1 << dcat) - 1 : diff), dcat);
		int zrun = 0;
		for (int i = 1; i < 64; i++) {
			const int v = coef[kJpegZigzag[i]];
			if (v == 0) {
				zrun++;
			} else {
				while (zrun >= 16) { bw.put(acT[0xF0].code, acT[0xF0].len); zrun -= 16; }
				const int cat = jpgCat(v);
				const int sym = (zrun << 4) | cat;
				bw.put(acT[sym].code, acT[sym].len);
				bw.put((uint32_t)(v < 0 ? v + (1 << cat) - 1 : v), cat);
				zrun = 0;
			}
		}
		if (zrun > 0) bw.put(acT[0x00].code, acT[0x00].len);
	};

	float bY[64], bCb[64], bCr[64];
	int qY[64], qCb[64], qCr[64];
	for (int by = 0; by < img.h; by += 8) {
		for (int bx = 0; bx < img.w; bx += 8) {
			for (int y = 0; y < 8; y++) {
				const int sy = std::min(img.h - 1, by + y);
				for (int x = 0; x < 8; x++) {
					const int sx = std::min(img.w - 1, bx + x);
					const uint16_t* p = img.px.data() + ((size_t)sy * img.w + sx) * 4;
					const float r = p[0] / 257.0f;
					const float g = p[1] / 257.0f;
					const float b = p[2] / 257.0f;
					bY[y * 8 + x] = (0.299f * r + 0.587f * g + 0.114f * b) - 128.0f;
					bCb[y * 8 + x] = (-0.168736f * r - 0.331264f * g + 0.5f * b);
					bCr[y * 8 + x] = (0.5f * r - 0.418688f * g - 0.081312f * b);
				}
			}
			jpgDct8x8(bY, qLum, qY);
			jpgDct8x8(bCb, qChr, qCb);
			jpgDct8x8(bCr, qChr, qCr);
			encodeBlk(qY, prevDc[0], dcL, acL);
			encodeBlk(qCb, prevDc[1], dcC, acC);
			encodeBlk(qCr, prevDc[2], dcC, acC);
		}
	}
	bw.flush();
	emitMarker(0xD9);  // EOI
	return true;
}

static bool decodeJPEG(const std::vector<uint8_t>& buf, ImageRGBA16* out) {
	if (buf.size() < 4 || buf[0] != 0xFF || buf[1] != 0xD8) return false;
	struct DecHuff {
		uint8_t bits[17] = {};
		uint8_t vals[256] = {};
		int minCode[17] = {}, maxCode[17] = {}, valPtr[17] = {};
		bool valid = false;
	};
	DecHuff huff[2][4];
	int qtbl[4][64] = {};
	struct Comp { uint8_t id, hs, vs, qt, dc, ac; } comp[4] = {};
	int nComp = 0, w = 0, h = 0;
	size_t sosData = 0;
	size_t pos = 2;
	while (pos + 2 <= buf.size()) {
		if (buf[pos] != 0xFF) return false;
		while (pos < buf.size() && buf[pos] == 0xFF) pos++;
		if (pos >= buf.size()) break;
		const uint8_t m = buf[pos++];
		if (m == 0xD9) break;
		if (m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;
		if (pos + 2 > buf.size()) return false;
		const uint16_t len = getU16BE(buf.data() + pos);
		if (len < 2 || pos + len > buf.size()) return false;
		const uint8_t* p = buf.data() + pos + 2;
		const uint8_t* end = buf.data() + pos + len;
		if (m == 0xDB) {
			while (p < end) {
				const uint8_t pq = (*p) >> 4, tq = (*p) & 0x0F; p++;
				if (tq >= 4 || pq != 0 || p + 64 > end) return false;
				for (int i = 0; i < 64; i++) qtbl[tq][kJpegZigzag[i]] = *p++;
			}
		} else if (m == 0xC4) {
			while (p < end) {
				const uint8_t tc = (*p) >> 4, th = (*p) & 0x0F; p++;
				if (tc >= 2 || th >= 4 || p + 16 > end) return false;
				DecHuff& dh = huff[tc][th];
				int total = 0;
				for (int l = 1; l <= 16; l++) { dh.bits[l] = *p++; total += dh.bits[l]; }
				if (total > 256 || p + total > end) return false;
				memcpy(dh.vals, p, (size_t)total); p += total;
				int code = 0, idx = 0;
				for (int l = 1; l <= 16; l++) {
					if (dh.bits[l] == 0) { dh.maxCode[l] = -1; }
					else {
						dh.valPtr[l] = idx;
						dh.minCode[l] = code;
						idx += dh.bits[l];
						code += dh.bits[l];
						dh.maxCode[l] = code - 1;
					}
					code <<= 1;
				}
				dh.valid = true;
			}
		} else if (m == 0xC0) {
			if (p + 6 > end) return false;
			h = getU16BE(p + 1);
			w = getU16BE(p + 3);
			nComp = p[5];
			p += 6;
			if (nComp != 3 || w <= 0 || h <= 0 || p + nComp * 3 > end) return false;
			for (int i = 0; i < nComp; i++) {
				comp[i].id = p[0];
				comp[i].hs = p[1] >> 4;
				comp[i].vs = p[1] & 0x0F;
				comp[i].qt = p[2];
				p += 3;
			}
		} else if (m == 0xDA) {
			const int ns = *p++;
			if (ns != nComp || p + ns * 2 > end) return false;
			for (int i = 0; i < ns; i++) {
				const uint8_t cid = *p++, tab = *p++;
				for (int c = 0; c < nComp; c++) {
					if (comp[c].id == cid) { comp[c].dc = tab >> 4; comp[c].ac = tab & 0x0F; }
				}
			}
			sosData = pos + len;
			break;
		}
		pos += len;
	}
	if (!sosData || w <= 0 || h <= 0 || nComp != 3) return false;
	struct BR {
		const uint8_t* p; const uint8_t* end; uint32_t buf = 0; int cnt = 0;
		int bit() {
			if (cnt == 0) {
				if (p >= end) return 0;
				uint8_t b = *p++;
				if (b == 0xFF) { if (p < end && *p == 0x00) p++; }
				buf = b; cnt = 8;
			}
			return (int)((buf >> (--cnt)) & 1u);
		}
		int bits(int n) { int v = 0; for (int i = 0; i < n; i++) v = (v << 1) | bit(); return v; }
		int dec(const DecHuff& dh) {
			int code = 0;
			for (int l = 1; l <= 16; l++) {
				code = (code << 1) | bit();
				if (code <= dh.maxCode[l]) return dh.vals[dh.valPtr[l] + (code - dh.minCode[l])];
			}
			return -1;
		}
	} br{buf.data() + sosData, buf.data() + buf.size()};

	static float cosT[8][8];
	static bool cInit = false;
	if (!cInit) {
		const float pi = 3.14159265358979f;
		for (int u = 0; u < 8; u++)
			for (int x = 0; x < 8; x++)
				cosT[u][x] = std::cos(((2.0f * x + 1.0f) * u * pi) / 16.0f);
		cInit = true;
	}
	auto idct = [&](const int in[64], const int q[64], float outP[64]) {
		float tmp[64];
		for (int y = 0; y < 8; y++) {
			for (int x = 0; x < 8; x++) {
				float s = 0.0f;
				for (int u = 0; u < 8; u++) s += (in[y * 8 + u] * q[y * 8 + u]) * (u == 0 ? 0.35355339f : 0.5f) * cosT[u][x];
				tmp[y * 8 + x] = s;
			}
		}
		for (int y = 0; y < 8; y++) {
			for (int x = 0; x < 8; x++) {
				float s = 0.0f;
				for (int v = 0; v < 8; v++) s += tmp[v * 8 + x] * (v == 0 ? 0.35355339f : 0.5f) * cosT[v][y];
				outP[y * 8 + x] = s;
			}
		}
	};
	int maxH = std::max({comp[0].hs, comp[1].hs, comp[2].hs});
	int maxV = std::max({comp[0].vs, comp[1].vs, comp[2].vs});
	if (maxH <= 0 || maxV <= 0 || maxH > 2 || maxV > 2) return false;
	const int mcuW = maxH * 8, mcuH = maxV * 8;
	const int mcusX = (w + mcuW - 1) / mcuW, mcusY = (h + mcuH - 1) / mcuH;
	int dcPred[3] = {0, 0, 0};
	out->w = w; out->h = h;
	out->px.assign((size_t)w * (size_t)h * 4, 65535);
	float yPlane[4][64], cbPlane[64], crPlane[64];
	for (int my = 0; my < mcusY; my++) {
		for (int mx = 0; mx < mcusX; mx++) {
			for (int c = 0; c < 3; c++) {
				const int blocks = comp[c].hs * comp[c].vs;
				for (int b = 0; b < blocks && b < 4; b++) {
					int coef[64] = {};
					const int s = br.dec(huff[0][comp[c].dc]);
					if (s < 0) return false;
					int diff = 0;
					if (s > 0) {
						diff = br.bits(s);
						if (diff < (1 << (s - 1))) diff -= (1 << s) - 1;
					}
					dcPred[c] += diff;
					coef[0] = dcPred[c];
					for (int k = 1; k < 64; ) {
						const int rs = br.dec(huff[1][comp[c].ac]);
						if (rs < 0) return false;
						if (rs == 0) break;
						k += (rs >> 4);
						const int sz = rs & 0x0F;
						if (sz == 0) continue;
						if (k >= 64) break;
						int v = br.bits(sz);
						if (v < (1 << (sz - 1))) v -= (1 << sz) - 1;
						coef[kJpegZigzag[k++]] = v;
					}
					if (c == 0) idct(coef, qtbl[comp[c].qt], yPlane[b]);
					else if (c == 1) idct(coef, qtbl[comp[c].qt], cbPlane);
					else idct(coef, qtbl[comp[c].qt], crPlane);
				}
			}
			for (int py = 0; py < mcuH; py++) {
				const int gy = my * mcuH + py;
				if (gy >= h) continue;
				for (int px = 0; px < mcuW; px++) {
					const int gx = mx * mcuW + px;
					if (gx >= w) continue;
					const int bx = (px / 8) < comp[0].hs ? (px / 8) : 0;
					const int by = (py / 8) < comp[0].vs ? (py / 8) : 0;
					const float Y = yPlane[by * comp[0].hs + bx][(py & 7) * 8 + (px & 7)] + 128.0f;
					const int cx = (px * comp[1].hs) / maxH;
					const int cy = (py * comp[1].vs) / maxV;
					const float Cb = cbPlane[(cy & 7) * 8 + (cx & 7)];
					const float Cr = crPlane[(cy & 7) * 8 + (cx & 7)];
					const uint8_t r = clampU8((int)std::lround(Y + 1.402f * Cr));
					const uint8_t g = clampU8((int)std::lround(Y - 0.344136f * Cb - 0.714136f * Cr));
					const uint8_t b = clampU8((int)std::lround(Y + 1.772f * Cb));
					uint16_t* dst = out->px.data() + ((size_t)gy * w + gx) * 4;
					dst[0] = (uint16_t)r * 257u;
					dst[1] = (uint16_t)g * 257u;
					dst[2] = (uint16_t)b * 257u;
					dst[3] = 65535;
				}
			}
		}
	}
	return true;
}

// ---------------------------------------------------------------- Lossless VP8L WebP encoder & decoder (RFC 9649)
static const uint8_t kVp8lCodeLenOrder[19] = {
	17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
};

static void vp8lBuildLengths(const uint32_t* freq, int nSym, int maxBits, uint8_t* lens) {
	memset(lens, 0, (size_t)nSym);
	struct Node { uint32_t freq; int sym; int l, r; };
	std::vector<Node> nodes;
	auto cmp = [&](int a, int b) { return nodes[a].freq > nodes[b].freq; };
	std::priority_queue<int, std::vector<int>, decltype(cmp)> pq(cmp);
	for (int i = 0; i < nSym; i++) {
		if (freq[i] > 0) {
			nodes.push_back({freq[i], i, -1, -1});
			pq.push((int)nodes.size() - 1);
		}
	}
	if (pq.empty()) return;
	if (pq.size() == 1) {
		lens[nodes[pq.top()].sym] = 1;
		return;
	}
	while (pq.size() > 1) {
		const int a = pq.top(); pq.pop();
		const int b = pq.top(); pq.pop();
		nodes.push_back({nodes[a].freq + nodes[b].freq, -1, a, b});
		pq.push((int)nodes.size() - 1);
	}
	auto dfs = [&](auto&& self, int u, int d) -> void {
		if (nodes[u].sym >= 0) {
			lens[nodes[u].sym] = (uint8_t)std::max(1, std::min(maxBits, d));
			return;
		}
		self(self, nodes[u].l, d + 1);
		self(self, nodes[u].r, d + 1);
	};
	dfs(dfs, pq.top(), 0);
	// Enforce Kraft inequality when clamping to maxBits.
	int counts[17] = {};
	for (int i = 0; i < nSym; i++) if (lens[i] > 0) counts[lens[i]]++;
	const int maxCode = 1 << maxBits;
	int kraft = 0;
	for (int l = 1; l <= maxBits; l++) kraft += counts[l] << (maxBits - l);
	while (kraft > maxCode) {
		for (int l = maxBits - 1; l >= 1; l--) {
			if (counts[l] > 0) {
				counts[l]--;
				counts[l + 1] += 2;
				kraft -= (1 << (maxBits - l)) - 2 * (1 << (maxBits - l - 1));
				// Recompute exactly.
				kraft = 0;
				for (int j = 1; j <= maxBits; j++) kraft += counts[j] << (maxBits - j);
				break;
			}
		}
		// Demote longest assigned symbol safely if needed.
		int moved = 0;
		for (int i = nSym - 1; i >= 0 && moved < 1; i--) {
			if (lens[i] > 0 && lens[i] < maxBits) {
				counts[lens[i]] = counts[lens[i]]; // kept consistent below
				lens[i]++;
				moved++;
			}
		}
		if (!moved) break;
		memset(counts, 0, sizeof counts);
		kraft = 0;
		for (int i = 0; i < nSym; i++) if (lens[i] > 0) { counts[lens[i]]++; kraft += 1 << (maxBits - lens[i]); }
	}
}

static void vp8lCanonicalCodes(const uint8_t* lens, int nSym, uint16_t* codes) {
	int blCount[17] = {}, nextCode[17] = {};
	for (int i = 0; i < nSym; i++) if (lens[i] > 0 && lens[i] <= 15) blCount[lens[i]]++;
	int code = 0;
	for (int b = 1; b <= 15; b++) {
		code = (code + blCount[b - 1]) << 1;
		nextCode[b] = code;
	}
	for (int i = 0; i < nSym; i++) {
		if (lens[i] > 0 && lens[i] <= 15) codes[i] = (uint16_t)nextCode[lens[i]]++;
		else codes[i] = 0;
	}
}

static void vp8lWriteTree(BitWriterLSB& bw, const uint8_t* lens, int nSym) {
	int uniqueCnt = 0, lastSym = 0;
	for (int i = 0; i < nSym; i++) {
		if (lens[i] > 0) { uniqueCnt++; lastSym = i; }
	}
	if (uniqueCnt <= 1) {
		bw.write(1, 1);  // simple code
		bw.write(0, 1);  // 1 symbol
		if (lastSym <= 1) {
			bw.write(0, 1);
			bw.write((uint32_t)lastSym, 1);
		} else {
			bw.write(1, 1);
			bw.write((uint32_t)lastSym, 8);
		}
		return;
	}
	bw.write(0, 1);  // normal code
	// Write code lengths literally using fixed 4-bit code-length alphabet (symbols 0..15).
	const int nCl = 19;
	bw.write((uint32_t)(nCl - 4), 4);
	// Assign length 4 to all 16 literal code-length symbols (0..15) so Kraft sum = 16/16 = 1!
	for (int i = 0; i < nCl; i++) {
		const uint8_t s = kVp8lCodeLenOrder[i];
		bw.write(s <= 15 ? 4u : 0u, 3);
	}
	uint8_t clLens[19] = {};
	uint16_t clCodes[19] = {};
	for (int s = 0; s <= 15; s++) clLens[s] = 4;
	vp8lCanonicalCodes(clLens, 19, clCodes);
	bw.write(0, 1);  // use_max_symbol = 0 (all nSym symbols follow)
	for (int i = 0; i < nSym; i++) {
		bw.writeRev(clCodes[lens[i]], 4);
	}
}

static bool encodeWEBP(const ImageRGBA16& img, int compression, std::vector<uint8_t>* out) {
	if (img.w <= 0 || img.h <= 0 || img.w > 16384 || img.h > 16384) return false;
	const int nPx = img.w * img.h;
	// Gentle bit-depth quantization at higher compression shrinks WebP output cleanly.
	const int qShift = compression <= 15 ? 0 : (compression <= 40 ? 1 : (compression <= 65 ? 2 : (compression <= 85 ? 3 : 4)));
	const uint8_t qMask = (uint8_t)(0xFFu << qShift);
	std::vector<uint8_t> chG((size_t)nPx), chR((size_t)nPx), chB((size_t)nPx), chA((size_t)nPx);
	uint32_t fG[280] = {}, fR[256] = {}, fB[256] = {}, fA[256] = {}, fD[40] = {};
	for (int i = 0; i < nPx; i++) {
		const uint16_t* p = img.px.data() + (size_t)i * 4;
		uint8_t r = (uint8_t)(((p[0] + 128) / 257) & qMask);
		uint8_t g = (uint8_t)(((p[1] + 128) / 257) & qMask);
		uint8_t b = (uint8_t)(((p[2] + 128) / 257) & qMask);
		uint8_t a = (uint8_t)((p[3] + 128) / 257);
		// SubtractGreen transform decorrelates RGB channels for much tighter Huffman coding.
		r = (uint8_t)(r - g);
		b = (uint8_t)(b - g);
		chG[i] = g; chR[i] = r; chB[i] = b; chA[i] = a;
		fG[g]++; fR[r]++; fB[b]++; fA[a]++;
	}
	uint8_t lG[280], lR[256], lB[256], lA[256], lD[40];
	uint16_t cG[280], cR[256], cB[256], cA[256], cD[40];
	vp8lBuildLengths(fG, 280, 15, lG); vp8lCanonicalCodes(lG, 280, cG);
	vp8lBuildLengths(fR, 256, 15, lR); vp8lCanonicalCodes(lR, 256, cR);
	vp8lBuildLengths(fB, 256, 15, lB); vp8lCanonicalCodes(lB, 256, cB);
	vp8lBuildLengths(fA, 256, 15, lA); vp8lCanonicalCodes(lA, 256, cA);
	vp8lBuildLengths(fD, 40, 15, lD);  vp8lCanonicalCodes(lD, 40, cD);

	std::vector<uint8_t> vp8l;
	vp8l.push_back(0x2F);  // VP8L signature
	BitWriterLSB bw{vp8l};
	bw.write((uint32_t)(img.w - 1), 14);
	bw.write((uint32_t)(img.h - 1), 14);
	bw.write(1, 1);  // alpha_is_used
	bw.write(0, 3);  // version = 0
	bw.write(1, 1);  // transform present
	bw.write(2, 2);  // SUBTRACT_GREEN_TRANSFORM
	bw.write(0, 1);  // no more transforms
	bw.write(0, 1);  // no color cache
	bw.write(0, 1);  // no meta huffman
	auto countUnique = [](const uint8_t* lens, int nSym) {
		int u = 0;
		for (int i = 0; i < nSym; i++) if (lens[i] > 0) u++;
		return u;
	};
	const bool emitG = countUnique(lG, 280) > 1;
	const bool emitR = countUnique(lR, 256) > 1;
	const bool emitB = countUnique(lB, 256) > 1;
	const bool emitA = countUnique(lA, 256) > 1;
	vp8lWriteTree(bw, lG, 280);
	vp8lWriteTree(bw, lR, 256);
	vp8lWriteTree(bw, lB, 256);
	vp8lWriteTree(bw, lA, 256);
	vp8lWriteTree(bw, lD, 40);
	for (int i = 0; i < nPx; i++) {
		if (emitG) bw.writeRev(cG[chG[i]], lG[chG[i]]);
		if (emitR) bw.writeRev(cR[chR[i]], lR[chR[i]]);
		if (emitB) bw.writeRev(cB[chB[i]], lB[chB[i]]);
		if (emitA) bw.writeRev(cA[chA[i]], lA[chA[i]]);
	}
	bw.flush();

	out->clear();
	const uint32_t pad = (uint32_t)(vp8l.size() & 1u);
	const uint32_t riffPayload = 4 + 8 + (uint32_t)vp8l.size() + pad;
	out->insert(out->end(), {'R', 'I', 'F', 'F'});
	putU32LE(*out, riffPayload);
	out->insert(out->end(), {'W', 'E', 'B', 'P'});
	out->insert(out->end(), {'V', 'P', '8', 'L'});
	putU32LE(*out, (uint32_t)vp8l.size());
	out->insert(out->end(), vp8l.begin(), vp8l.end());
	if (pad) out->push_back(0);
	return true;
}

static bool decodeWEBP(const std::vector<uint8_t>& buf, ImageRGBA16* out) {
	if (buf.size() < 25 || memcmp(buf.data(), "RIFF", 4) != 0 || memcmp(buf.data() + 8, "WEBP", 4) != 0) return false;
	if (memcmp(buf.data() + 12, "VP8L", 4) != 0) return false;
	const uint32_t vpSize = getU32LE(buf.data() + 16);
	if (20 + vpSize > buf.size() || vpSize < 5 || buf[20] != 0x2F) return false;
	struct BR {
		const uint8_t* p; size_t len, pos = 0; uint64_t buf = 0; int cnt = 0;
		uint32_t read(int n) {
			while (cnt < n && pos < len) { buf |= ((uint64_t)p[pos++]) << cnt; cnt += 8; }
			const uint32_t v = (uint32_t)(buf & ((1ull << n) - 1ull));
			buf >>= n; cnt = std::max(0, cnt - n);
			return v;
		}
	} br{buf.data() + 21, vpSize - 1};
	const int w = (int)br.read(14) + 1;
	const int h = (int)br.read(14) + 1;
	br.read(1);  // alpha
	if (br.read(3) != 0) return false;
	bool subGreen = false;
	while (br.read(1)) {
		const uint32_t t = br.read(2);
		if (t == 2) subGreen = true;
		else return false;
	}
	if (br.read(1)) return false;  // color cache
	if (br.read(1)) return false;  // meta huffman

	struct Tree {
		bool simple = false;
		int sym0 = 0, sym1 = 0;
		int counts[16] = {};
		std::vector<int> syms;
		int decode(BR& b) const {
			if (simple) return sym0 == sym1 ? sym0 : (b.read(1) ? sym1 : sym0);
			int code = 0, first = 0, idx = 0;
			for (int l = 1; l <= 15; l++) {
				code |= (int)b.read(1);
				const int c = counts[l];
				if (code - c < first) return syms[idx + (code - first)];
				idx += c; first += c; first <<= 1; code <<= 1;
			}
			return 0;
		}
	};
	auto buildTree = [&](Tree& t, const uint8_t* lens, int nSym) {
		t.simple = false;
		memset(t.counts, 0, sizeof t.counts);
		for (int i = 0; i < nSym; i++) if (lens[i] > 0 && lens[i] <= 15) t.counts[lens[i]]++;
		int offs[16] = {}, sum = 0;
		for (int l = 1; l <= 15; l++) { offs[l] = sum; sum += t.counts[l]; }
		t.syms.assign((size_t)std::max(1, sum), 0);
		for (int i = 0; i < nSym; i++) if (lens[i] > 0 && lens[i] <= 15) t.syms[offs[lens[i]]++] = i;
	};
	auto readTree = [&](Tree& t, int nSym) -> bool {
		if (br.read(1)) {
			t.simple = true;
			const int num = (int)br.read(1) + 1;
			const int is8 = (int)br.read(1);
			t.sym0 = (int)br.read(is8 ? 8 : 1);
			t.sym1 = (num == 2) ? (int)br.read(8) : t.sym0;
			return true;
		}
		const int nCl = (int)br.read(4) + 4;
		uint8_t clLens[19] = {};
		for (int i = 0; i < nCl && i < 19; i++) clLens[kVp8lCodeLenOrder[i]] = (uint8_t)br.read(3);
		Tree clTree;
		buildTree(clTree, clLens, 19);
		int maxSym = nSym;
		if (br.read(1)) {
			const int lbits = 2 + 2 * (int)br.read(3);
			maxSym = 2 + (int)br.read(lbits);
		}
		std::vector<uint8_t> lens((size_t)nSym, 0);
		int prevNonZero = 8;
		for (int i = 0; i < maxSym && i < nSym; ) {
			const int s = clTree.decode(br);
			if (s < 16) {
				lens[i++] = (uint8_t)s;
				if (s != 0) prevNonZero = s;
			} else if (s == 16) {
				int rep = 3 + (int)br.read(2);
				while (rep-- > 0 && i < nSym) lens[i++] = (uint8_t)prevNonZero;
			} else if (s == 17) {
				int rep = 3 + (int)br.read(3);
				while (rep-- > 0 && i < nSym) lens[i++] = 0;
			} else if (s == 18) {
				int rep = 11 + (int)br.read(7);
				while (rep-- > 0 && i < nSym) lens[i++] = 0;
			}
		}
		buildTree(t, lens.data(), nSym);
		return true;
	};
	Tree tG, tR, tB, tA, tD;
	if (!readTree(tG, 280) || !readTree(tR, 256) || !readTree(tB, 256) || !readTree(tA, 256) || !readTree(tD, 40)) return false;
	const int nPx = w * h;
	out->w = w; out->h = h;
	out->px.resize((size_t)nPx * 4);
	for (int i = 0; i < nPx; i++) {
		const int g = tG.decode(br);
		if (g >= 256) return false;
		uint8_t r = (uint8_t)tR.decode(br);
		uint8_t b = (uint8_t)tB.decode(br);
		uint8_t a = (uint8_t)tA.decode(br);
		if (subGreen) { r = (uint8_t)(r + g); b = (uint8_t)(b + g); }
		out->px[i * 4 + 0] = (uint16_t)r * 257u;
		out->px[i * 4 + 1] = (uint16_t)(g & 0xFF) * 257u;
		out->px[i * 4 + 2] = (uint16_t)b * 257u;
		out->px[i * 4 + 3] = (uint16_t)a * 257u;
	}
	return true;
}

// ---------------------------------------------------------------- Public API
bool loadImage(const char* path, ImageRGBA16* out) {
	if (!path || !out) return false;
	std::vector<uint8_t> buf;
	if (!readAllBytes(path, &buf)) return false;
	if (buf.size() >= 8 && buf[0] == 0x89 && buf[1] == 'P' && buf[2] == 'N' && buf[3] == 'G') {
		if (decodePNG16or8(buf, out)) return true;
		// Fallback to SDL_LoadPNG for interlaced / palette PNGs.
		SDL_Surface* s = SDL_LoadPNG(path);
		if (!s) return false;
		SDL_Surface* rgba = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
		SDL_DestroySurface(s);
		if (!rgba) return false;
		out->w = rgba->w;
		out->h = rgba->h;
		out->px.resize((size_t)out->w * (size_t)out->h * 4);
		for (int y = 0; y < out->h; y++) {
			const uint8_t* src = (const uint8_t*)rgba->pixels + (size_t)y * rgba->pitch;
			uint16_t* dst = out->px.data() + (size_t)y * out->w * 4;
			for (int x = 0; x < out->w * 4; x++) dst[x] = (uint16_t)src[x] * 257u;
		}
		SDL_DestroySurface(rgba);
		return true;
	}
	if (buf.size() >= 2 && buf[0] == 0xFF && buf[1] == 0xD8) return decodeJPEG(buf, out);
	if (buf.size() >= 16 && memcmp(buf.data(), "RIFF", 4) == 0 && memcmp(buf.data() + 8, "WEBP", 4) == 0) return decodeWEBP(buf, out);
	return false;
}

bool encodeToMemory(const ImageRGBA16& img, const ExportOpts& opts, std::vector<uint8_t>* outBytes) {
	if (!outBytes || img.w <= 0 || img.h <= 0) return false;
	const ExportFormat effFmt = effectiveFormat(opts.fmt, opts.hdr16);
	const int tw = opts.outW > 0 ? opts.outW : img.w;
	const int th = opts.outH > 0 ? opts.outH : img.h;
	const int comp = std::max(0, std::min(100, opts.compression));
	if (tw == img.w && th == img.h) {
		if (effFmt == FMT_JPEG) return encodeJPEG(img, comp, outBytes);
		if (effFmt == FMT_WEBP) return encodeWEBP(img, comp, outBytes);
		return encodePNG(img, opts.hdr16, comp, outBytes);
	}
	ImageRGBA16 scaled = resizeBilinear(img, tw, th);
	if (effFmt == FMT_JPEG) return encodeJPEG(scaled, comp, outBytes);
	if (effFmt == FMT_WEBP) return encodeWEBP(scaled, comp, outBytes);
	return encodePNG(scaled, opts.hdr16, comp, outBytes);
}

bool saveImage(const char* path, const ImageRGBA16& img, const ExportOpts& opts) {
	std::vector<uint8_t> bytes;
	if (!encodeToMemory(img, opts, &bytes)) return false;
	return writeAllBytes(path, bytes);
}

size_t estimateExportSize(const ImageRGBA16& img, const ExportOpts& opts) {
	if (img.w <= 0 || img.h <= 0) return 0;
	const int tw = opts.outW > 0 ? opts.outW : img.w;
	const int th = opts.outH > 0 ? opts.outH : img.h;
	// Sample up to 240px wide for instant interactive slider feedback, scaled by pixel area.
	const float targetMax = 240.0f;
	if ((float)tw <= targetMax) {
		std::vector<uint8_t> bytes;
		return encodeToMemory(img, opts, &bytes) ? bytes.size() : 0;
	}
	const float k = targetMax / (float)tw;
	const int sw = std::max(8, (int)std::lround(tw * k));
	const int sh = std::max(8, (int)std::lround(th * k));
	ExportOpts sOpts = opts;
	sOpts.outW = sw;
	sOpts.outH = sh;
	std::vector<uint8_t> bytes;
	if (!encodeToMemory(img, sOpts, &bytes)) return 0;
	const double areaRatio = ((double)tw * (double)th) / ((double)sw * (double)sh);
	return (size_t)std::llround((double)bytes.size() * areaRatio);
}

// ---------------------------------------------------------------- Native OS Save Dialog
static std::mutex sDlgMtx;
static bool sDlgOpen = false;
static bool sDlgReady = false;
static bool sDlgCancelled = false;
static std::string sDlgPath;

static void SDLCALL onSaveDialog(void*, const char* const* filelist, int) {
	std::lock_guard<std::mutex> lk(sDlgMtx);
	sDlgOpen = false;
	sDlgReady = true;
	if (filelist && filelist[0] && filelist[0][0]) {
		sDlgCancelled = false;
		sDlgPath = filelist[0];
	} else {
		sDlgCancelled = true;
		sDlgPath.clear();
	}
}

void showSaveDialog(const char* defaultName, ExportFormat fmt) {
	{
		std::lock_guard<std::mutex> lk(sDlgMtx);
		sDlgOpen = true;
		sDlgReady = false;
		sDlgCancelled = false;
		sDlgPath.clear();
	}
	static const SDL_DialogFileFilter kPngF[1] = {{"PNG Image", "png"}};
	static const SDL_DialogFileFilter kJpgF[1] = {{"JPEG Image", "jpg;jpeg"}};
	static const SDL_DialogFileFilter kWebpF[1] = {{"WebP Image", "webp"}};
	const SDL_DialogFileFilter* flt = fmt == FMT_JPEG ? kJpgF : (fmt == FMT_WEBP ? kWebpF : kPngF);
	SDL_ShowSaveFileDialog(onSaveDialog, nullptr, gfx::window(), flt, 1, defaultName);
}

bool pollSaveDialog(char* outPath, int cap, bool* cancelled) {
	std::lock_guard<std::mutex> lk(sDlgMtx);
	if (!sDlgReady) return false;
	sDlgReady = false;
	if (cancelled) *cancelled = sDlgCancelled;
	if (!sDlgCancelled && outPath && cap > 0) snprintf(outPath, (size_t)cap, "%s", sDlgPath.c_str());
	return true;
}

bool saveDialogOpen() {
	std::lock_guard<std::mutex> lk(sDlgMtx);
	return sDlgOpen;
}

void* createPreviewTex(int w, int h) {
	if (!gfx::renderer() || w <= 0 || h <= 0) return nullptr;
	SDL_Texture* t = SDL_CreateTexture(gfx::renderer(), SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h);
	if (t) SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
	return t;
}

void updatePreviewTex(void* tex, const uint8_t* rgba, int w, int h) {
	if (!tex || !rgba || w <= 0 || h <= 0) return;
	SDL_Texture* t = (SDL_Texture*)tex;
	void* pixels = nullptr;
	int pitch = 0;
	if (SDL_LockTexture(t, nullptr, &pixels, &pitch) && pixels) {
		const int rowBytes = w * 4;
		for (int y = 0; y < h; y++) {
			memcpy((uint8_t*)pixels + (size_t)y * pitch, rgba + (size_t)y * rowBytes, rowBytes);
		}
		SDL_UnlockTexture(t);
	} else {
		SDL_UpdateTexture(t, nullptr, rgba, w * 4);
	}
}

void destroyPreviewTex(void* tex) {
	if (tex) SDL_DestroyTexture((SDL_Texture*)tex);
}

}  // namespace photo_io
#endif

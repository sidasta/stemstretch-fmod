// Source audio for the stretch, from the bytes FMOD hands the plug-in (DecodeSource). Three forms:
// - Ogg Vorbis ("OggS..."): kept compressed and decoded on demand round the read position
//   (VorbisStream), so a long stem costs about its compressed size in memory.
// - A StemStretch stem ("RIFF....SSTM"): an "ogg " chunk holding Ogg Vorbis plus an optional
//   "ssch" chunk; what StemStretch's Export for FMOD writes.
// - RIFF WAV, decoded in full to floats when it loads: PCM 16/24/32-bit, 32-bit float, or IMA ADPCM (format 0x11, 4:1 against 16-bit;
// the stretch smears its quantisation noise into the texture, so it costs nothing audible), any
// channel count. An optional "ssch" chunk carries chroma for chord focus (StemStretch's export
// writes the whole song's, so a stem's focus follows the song's chords, not only its own notes):
//   u32 version (1), f32 hop seconds, u32 count, then count * 12 f32 values.
#pragma once

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace stemstretch
{
	class VorbisStream;

	struct SourceAudio
	{
		int channels = 0;
		int sampleRate = 0;
		long long frames = 0;
		std::vector<float> samples; // interleaved; empty for Vorbis
		std::shared_ptr<VorbisStream> vorbis; // set for Vorbis (frames and sampleRate are then the engine's, after Resample)
		std::vector<unsigned char> raw; // the bytes as given, for getparameterdata
		std::vector<float> chroma;       // 12 per chromaHop frames, for chord focus (ComputeChroma)
		int chromaHop = 0;               // source frames per chroma value (set once the rate is final)
		double chromaHopSeconds = 0.0;   // from an ssch chunk; 0 if the file had none

		float At(long long frame, int channel) const
		{
			return samples[(size_t)frame * channels + channel];
		}

		// Copies `count` frames of one channel starting at `start`, wrapping round the end (the
		// source loops). For Vorbis this decodes as needed, so it is not const in effect: call it
		// from one thread at a time.
		void Read(long long start, int count, int channel, float* dst) const;
	};

	// Fills `out` from the bytes (which must outlive it: Vorbis decodes from them in place).
	bool DecodeSource(const unsigned char* data, size_t size, SourceAudio& out, std::string& error);

	inline uint32_t ReadU32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
	inline uint16_t ReadU16(const unsigned char* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

	// An "ssch" chunk's body: u32 version (1), f32 hop seconds, u32 count, count * 12 f32.
	inline void ParseChroma(const unsigned char* body, size_t chunkSize, size_t avail, SourceAudio& out)
	{
		if (chunkSize < 12 || avail < 12 || ReadU32(body) != 1)
		{
			return;
		}
		float hop;
		std::memcpy(&hop, body + 4, 4);
		const uint32_t count = ReadU32(body + 8);
		const size_t bytes = (size_t)count * 12 * 4;
		if (hop > 0.0f && count > 0 && 12 + bytes <= chunkSize && 12 + bytes <= avail)
		{
			out.chroma.resize((size_t)count * 12);
			std::memcpy(out.chroma.data(), body + 12, bytes);
			out.chromaHopSeconds = hop;
		}
	}

	// IMA/DVI ADPCM as Microsoft's WAV format 0x11 lays it out: each block starts with one 4-byte
	// header per channel (the first sample as int16, the step index, a reserved byte), then the
	// channels' 4-bit codes interleaved in 4-byte groups (8 samples per group), low nibble first.
	inline bool DecodeImaAdpcm(const unsigned char* data, size_t size, int channels, int blockAlign,
		int samplesPerBlock, long long factFrames, std::vector<float>& out, std::string& error)
	{
		static const int StepTable[89] = {
			7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
			73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408,
			449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
			2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
			9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
			32767};
		static const int IndexTable[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
		if (blockAlign <= 4 * channels || ((blockAlign - 4 * channels) % (4 * channels)) != 0)
		{
			error = "IMA ADPCM WAV has an unusable block size";
			return false;
		}
		const int perBlock = (blockAlign - 4 * channels) * 8 / (4 * channels) + 1;
		if (samplesPerBlock != 0 && samplesPerBlock != perBlock)
		{
			error = "IMA ADPCM WAV's samples per block doesn't match its block size";
			return false;
		}
		const size_t blocks = size / (size_t)blockAlign;
		long long frames = (long long)blocks * perBlock;
		if (factFrames > 0 && factFrames < frames)
		{
			frames = factFrames;
		}
		out.assign((size_t)frames * channels, 0.0f);
		std::vector<int> predictor(channels), index(channels);
		for (size_t b = 0; b < blocks; ++b)
		{
			const unsigned char* block = data + b * (size_t)blockAlign;
			const long long first = (long long)b * perBlock;
			for (int c = 0; c < channels; ++c)
			{
				predictor[c] = (int16_t)ReadU16(block + 4 * c);
				index[c] = block[4 * c + 2] > 88 ? 88 : block[4 * c + 2];
				if (first < frames)
				{
					out[(size_t)first * channels + c] = predictor[c] / 32768.0f;
				}
			}
			const unsigned char* codes = block + 4 * channels;
			const int groups = (perBlock - 1) / 8;
			for (int g = 0; g < groups; ++g)
			{
				for (int c = 0; c < channels; ++c)
				{
					const unsigned char* group = codes + ((size_t)g * channels + c) * 4;
					for (int n = 0; n < 8; ++n)
					{
						const int code = (group[n >> 1] >> ((n & 1) * 4)) & 15;
						const int step = StepTable[index[c]];
						int diff = step >> 3;
						if (code & 4) diff += step;
						if (code & 2) diff += step >> 1;
						if (code & 1) diff += step >> 2;
						int p = predictor[c] + ((code & 8) ? -diff : diff);
						predictor[c] = p < -32768 ? -32768 : (p > 32767 ? 32767 : p);
						const int i = index[c] + IndexTable[code];
						index[c] = i < 0 ? 0 : (i > 88 ? 88 : i);
						const long long frame = first + 1 + (long long)g * 8 + n;
						if (frame < frames)
						{
							out[(size_t)frame * channels + c] = predictor[c] / 32768.0f;
						}
					}
				}
			}
		}
		return true;
	}

	// Returns false with a reason if the bytes aren't a WAV file it can read.
	inline bool DecodeWav(const unsigned char* data, size_t size, SourceAudio& out, std::string& error)
	{
		if (size < 12 || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0)
		{
			error = "not a RIFF/WAVE file";
			return false;
		}
		int format = 0, channels = 0, rate = 0, bits = 0, blockAlign = 0, samplesPerBlock = 0;
		long long factFrames = 0;
		const unsigned char* pcm = nullptr;
		size_t pcmSize = 0;
		size_t pos = 12;
		while (pos + 8 <= size)
		{
			const uint32_t chunkSize = ReadU32(data + pos + 4);
			const unsigned char* body = data + pos + 8;
			const size_t avail = size - (pos + 8);
			if (std::memcmp(data + pos, "fmt ", 4) == 0 && chunkSize >= 16 && avail >= 16)
			{
				format = ReadU16(body);
				channels = ReadU16(body + 2);
				rate = (int)ReadU32(body + 4);
				blockAlign = ReadU16(body + 12);
				bits = ReadU16(body + 14);
				if (format == 0x11 && chunkSize >= 20 && avail >= 20)
				{
					samplesPerBlock = ReadU16(body + 18);
				}
				if (format == 0xFFFE && chunkSize >= 26 && avail >= 26)
				{
					format = ReadU16(body + 24); // WAVE_FORMAT_EXTENSIBLE: the sub-format's first two bytes
				}
			}
			else if (std::memcmp(data + pos, "ssch", 4) == 0)
			{
				ParseChroma(body, chunkSize, avail, out);
			}
			else if (std::memcmp(data + pos, "fact", 4) == 0 && chunkSize >= 4 && avail >= 4)
			{
				factFrames = ReadU32(body);
			}
			else if (std::memcmp(data + pos, "data", 4) == 0)
			{
				pcm = body;
				pcmSize = chunkSize < avail ? chunkSize : avail;
			}
			pos += 8 + chunkSize + (chunkSize & 1);
		}
		if (!pcm || channels <= 0 || rate <= 0)
		{
			error = "WAV has no fmt or data chunk";
			return false;
		}
		if (format == 0x11 && bits == 4)
		{
			out.channels = channels;
			out.sampleRate = rate;
			if (!DecodeImaAdpcm(pcm, pcmSize, channels, blockAlign, samplesPerBlock, factFrames, out.samples, error))
			{
				return false;
			}
			out.frames = (long long)(out.samples.size() / channels);
			return true;
		}
		const bool isFloat = format == 3 && bits == 32;
		const bool isPcm = format == 1 && (bits == 16 || bits == 24 || bits == 32);
		if (!isFloat && !isPcm)
		{
			error = "WAV must be 16/24/32-bit PCM, 32-bit float or IMA ADPCM";
			return false;
		}
		const int bytes = bits / 8;
		const long long frames = (long long)(pcmSize / ((size_t)bytes * channels));
		out.channels = channels;
		out.sampleRate = rate;
		out.frames = frames;
		out.samples.resize((size_t)frames * channels);
		const unsigned char* p = pcm;
		for (size_t i = 0; i < out.samples.size(); ++i, p += bytes)
		{
			float v;
			if (isFloat)
			{
				std::memcpy(&v, p, 4);
			}
			else if (bits == 16)
			{
				v = (int16_t)ReadU16(p) / 32768.0f;
			}
			else if (bits == 24)
			{
				int32_t s = (p[0] << 8) | (p[1] << 16) | (p[2] << 24);
				v = (s >> 8) / 8388608.0f;
			}
			else
			{
				v = (int32_t)ReadU32(p) / 2147483648.0f;
			}
			out.samples[i] = v;
		}
		return true;
	}

	// Linear-interpolation resample in place (the spike's way of matching the mixer rate).
	inline void Resample(SourceAudio& audio, int rate)
	{
		if (audio.vorbis)
		{
			// Vorbis resamples as it reads (SourceAudio::Read); only the engine-rate length changes.
			audio.frames = (long long)((double)audio.frames * rate / audio.sampleRate);
			audio.sampleRate = rate;
			return;
		}
		if (audio.sampleRate == rate || audio.frames == 0)
		{
			return;
		}
		const double ratio = (double)audio.sampleRate / rate;
		const long long outFrames = (long long)(audio.frames / ratio);
		std::vector<float> out((size_t)outFrames * audio.channels);
		for (long long i = 0; i < outFrames; ++i)
		{
			const double src = i * ratio;
			const long long a = (long long)src;
			const long long b = a + 1 < audio.frames ? a + 1 : a;
			const float t = (float)(src - a);
			for (int c = 0; c < audio.channels; ++c)
			{
				out[(size_t)i * audio.channels + c] = audio.At(a, c) * (1 - t) + audio.At(b, c) * t;
			}
		}
		audio.samples.swap(out);
		audio.frames = outFrames;
		audio.sampleRate = rate;
	}
}

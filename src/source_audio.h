// Source audio for the stretch: decoded once from the bytes FMOD hands the plug-in.
// The spike reads RIFF WAV (PCM 16/24/32-bit or 32-bit float, any channel count).
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace stemstretch
{
	struct SourceAudio
	{
		int channels = 0;
		int sampleRate = 0;
		long long frames = 0;
		std::vector<float> samples; // interleaved
		std::vector<unsigned char> raw; // the bytes as given, for getparameterdata

		float At(long long frame, int channel) const
		{
			return samples[(size_t)frame * channels + channel];
		}
	};

	inline uint32_t ReadU32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
	inline uint16_t ReadU16(const unsigned char* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

	// Returns false with a reason if the bytes aren't a WAV file it can read.
	inline bool DecodeWav(const unsigned char* data, size_t size, SourceAudio& out, std::string& error)
	{
		if (size < 12 || std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "WAVE", 4) != 0)
		{
			error = "not a RIFF/WAVE file";
			return false;
		}
		int format = 0, channels = 0, rate = 0, bits = 0;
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
				bits = ReadU16(body + 14);
				if (format == 0xFFFE && chunkSize >= 26 && avail >= 26)
				{
					format = ReadU16(body + 24); // WAVE_FORMAT_EXTENSIBLE: the sub-format's first two bytes
				}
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
		const bool isFloat = format == 3 && bits == 32;
		const bool isPcm = format == 1 && (bits == 16 || bits == 24 || bits == 32);
		if (!isFloat && !isPcm)
		{
			error = "WAV must be 16/24/32-bit PCM or 32-bit float";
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

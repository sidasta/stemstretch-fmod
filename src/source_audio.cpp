#include "source_audio.h"

#include "vorbis_stream.h"

#include <algorithm>
#include <cmath>

namespace stemstretch
{
	namespace
	{
		// [start, start + count) of one channel, inside the source (no wrapping).
		void ReadSpan(const SourceAudio& audio, long long start, int count, int channel, float* dst)
		{
			if (!audio.vorbis)
			{
				const float* src = audio.samples.data() + (size_t)start * audio.channels + channel;
				for (int i = 0; i < count; ++i)
				{
					dst[i] = src[(size_t)i * audio.channels];
				}
				return;
			}
			VorbisStream& v = *audio.vorbis;
			if (v.SampleRate() == audio.sampleRate)
			{
				v.Read(start, count, channel, dst);
				return;
			}
			// Linear interpolation from the stream's rate to the engine's, as Resample does for WAV.
			const double ratio = (double)v.SampleRate() / audio.sampleRate;
			const long long first = (long long)std::floor(start * ratio);
			const long long last = (long long)std::floor((start + count - 1) * ratio) + 1;
			static thread_local std::vector<float> span;
			span.resize((size_t)(last - first + 1));
			v.Read(first, (int)span.size(), channel, span.data());
			const long long lastValid = v.Frames() - 1;
			for (int i = 0; i < count; ++i)
			{
				const double s = (start + i) * ratio;
				const long long a = (long long)s;
				const float t = (float)(s - a);
				const float x0 = span[(size_t)(a - first)];
				const float x1 = a + 1 <= lastValid ? span[(size_t)(a + 1 - first)] : x0;
				dst[i] = x0 * (1 - t) + x1 * t;
			}
		}

		bool DecodeVorbis(const unsigned char* data, size_t size, SourceAudio& out, std::string& error)
		{
			out.vorbis = VorbisStream::Open(data, size, error);
			if (!out.vorbis)
			{
				return false;
			}
			out.channels = out.vorbis->Channels();
			out.sampleRate = out.vorbis->SampleRate();
			out.frames = out.vorbis->Frames();
			out.samples.clear();
			return true;
		}
	}

	void SourceAudio::Read(long long start, int count, int channel, float* dst) const
	{
		if (frames <= 0)
		{
			std::fill(dst, dst + count, 0.0f);
			return;
		}
		long long pos = start % frames;
		if (pos < 0)
		{
			pos += frames;
		}
		int done = 0;
		while (done < count)
		{
			const int take = (int)std::min<long long>(count - done, frames - pos);
			ReadSpan(*this, pos, take, channel, dst + done);
			done += take;
			pos = 0;
		}
	}

	bool DecodeSource(const unsigned char* data, size_t size, SourceAudio& out, std::string& error)
	{
		if (size >= 4 && std::memcmp(data, "OggS", 4) == 0)
		{
			return DecodeVorbis(data, size, out, error);
		}
		if (size >= 12 && std::memcmp(data, "RIFF", 4) == 0 && std::memcmp(data + 8, "SSTM", 4) == 0)
		{
			const unsigned char* ogg = nullptr;
			size_t oggSize = 0;
			size_t pos = 12;
			while (pos + 8 <= size)
			{
				const uint32_t chunkSize = ReadU32(data + pos + 4);
				const unsigned char* body = data + pos + 8;
				const size_t avail = size - (pos + 8);
				if (std::memcmp(data + pos, "ogg ", 4) == 0)
				{
					ogg = body;
					oggSize = chunkSize < avail ? chunkSize : avail;
				}
				else if (std::memcmp(data + pos, "ssch", 4) == 0)
				{
					ParseChroma(body, chunkSize, avail, out);
				}
				pos += 8 + (size_t)chunkSize + (chunkSize & 1);
			}
			if (!ogg)
			{
				error = "StemStretch stem has no ogg chunk";
				return false;
			}
			return DecodeVorbis(ogg, oggSize, out, error);
		}
		return DecodeWav(data, size, out, error);
	}
}

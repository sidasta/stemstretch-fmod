#include "vorbis_stream.h"

#include <algorithm>
#include <climits>

// The declarations only; the decoder itself is compiled from third_party/stb_vorbis/stb_vorbis.c.
#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "../third_party/stb_vorbis/stb_vorbis.c"

namespace stemstretch
{
	std::shared_ptr<VorbisStream> VorbisStream::Open(const unsigned char* data, size_t size, std::string& error)
	{
		if (size > (size_t)INT_MAX)
		{
			error = "Ogg Vorbis data over 2 GB";
			return nullptr;
		}
		int err = 0;
		stb_vorbis* v = stb_vorbis_open_memory(data, (int)size, &err, nullptr);
		if (!v)
		{
			error = "not an Ogg Vorbis stream (stb_vorbis error " + std::to_string(err) + ")";
			return nullptr;
		}
		const stb_vorbis_info info = stb_vorbis_get_info(v);
		const unsigned int length = stb_vorbis_stream_length_in_samples(v);
		if (info.channels <= 0 || info.sample_rate == 0 || length == 0)
		{
			stb_vorbis_close(v);
			error = "Ogg Vorbis stream is empty";
			return nullptr;
		}
		std::shared_ptr<VorbisStream> s(new VorbisStream());
		s->decoder = v;
		s->channels = info.channels;
		s->sampleRate = (int)info.sample_rate;
		s->frames = length;
		for (Block& b : s->blocks)
		{
			b.data.assign((size_t)BlockFrames * s->channels, 0.0f);
		}
		return s;
	}

	VorbisStream::~VorbisStream()
	{
		if (decoder)
		{
			stb_vorbis_close(decoder);
		}
	}

	const VorbisStream::Block& VorbisStream::Get(long long blockIndex)
	{
		Block* victim = &blocks[0];
		for (Block& b : blocks)
		{
			if (b.index == blockIndex)
			{
				b.lastUse = ++useCounter;
				return b;
			}
			if (b.lastUse < victim->lastUse)
			{
				victim = &b;
			}
		}
		const long long start = blockIndex * BlockFrames;
		if (decoderPos != start)
		{
			stb_vorbis_seek(decoder, (unsigned int)start);
		}
		int got = 0;
		while (got < BlockFrames)
		{
			const int n = stb_vorbis_get_samples_float_interleaved(decoder, channels, victim->data.data() + (size_t)got * channels,
				(BlockFrames - got) * channels);
			if (n <= 0)
			{
				break;
			}
			got += n;
		}
		std::fill(victim->data.begin() + (size_t)got * channels, victim->data.end(), 0.0f);
		decoderPos = start + got;
		victim->index = blockIndex;
		victim->lastUse = ++useCounter;
		++blocksDecoded;
		return *victim;
	}

	void VorbisStream::Read(long long start, int count, int channel, float* dst)
	{
		int i = 0;
		while (i < count)
		{
			const long long f = start + i;
			if (f < 0 || f >= frames)
			{
				dst[i++] = 0.0f;
				continue;
			}
			const long long blockIndex = f / BlockFrames;
			const Block& b = Get(blockIndex);
			const int offset = (int)(f - blockIndex * BlockFrames);
			const int take = (int)std::min<long long>({(long long)count - i, (long long)BlockFrames - offset, frames - f});
			const float* src = b.data.data() + (size_t)offset * channels + channel;
			for (int k = 0; k < take; ++k)
			{
				dst[i + k] = src[(size_t)k * channels];
			}
			i += take;
		}
	}

	void VorbisStream::Prewarm(long long start, long long count)
	{
		const long long first = std::max(0LL, start) / BlockFrames;
		const long long last = (std::min(frames, start + count) - 1) / BlockFrames;
		for (long long b = first; b <= last; ++b)
		{
			Get(b);
		}
	}
}

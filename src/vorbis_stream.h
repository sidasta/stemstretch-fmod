// An Ogg Vorbis stem kept compressed in memory and decoded on demand, a block at a time, into a
// small cache round where the stretch is reading. The stretch reads its source slowly (at 8x,
// about 6,000 frames a second) and in windows of at most about 1.4 s, so a cache of a few
// seconds holds everything it needs and a new block is decoded only now and then. A 7-minute
// stereo stem then costs its compressed size plus 2 MB, not the 160 MB of decoded floats.
//
// Not thread-safe: one thread at a time (the loading thread before the source is published,
// then the mixer).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct stb_vorbis;

namespace stemstretch
{
	class VorbisStream
	{
	public:
		static constexpr int BlockFrames = 4096;
		static constexpr int CacheBlocks = 64; // 262,144 frames: about 5.5 s at 48 kHz

		// The bytes must outlive the stream (the plug-in keeps them as the source's raw data).
		static std::shared_ptr<VorbisStream> Open(const unsigned char* data, size_t size, std::string& error);
		~VorbisStream();

		int Channels() const { return channels; }
		int SampleRate() const { return sampleRate; }
		long long Frames() const { return frames; }

		// Copies `count` frames of one channel starting at `start`; frames outside the stream read as 0.
		void Read(long long start, int count, int channel, float* dst);

		// Decodes the blocks covering [start, start + count) ahead of time.
		void Prewarm(long long start, long long count);

		long long BlocksDecoded() const { return blocksDecoded; }

	private:
		struct Block
		{
			long long index = -1;
			uint64_t lastUse = 0;
			std::vector<float> data; // BlockFrames * channels, interleaved
		};

		VorbisStream() = default;
		const Block& Get(long long blockIndex);

		stb_vorbis* decoder = nullptr;
		int channels = 0;
		int sampleRate = 0;
		long long frames = 0;
		long long decoderPos = 0; // the next frame the decoder will produce
		uint64_t useCounter = 0;
		long long blocksDecoded = 0;
		Block blocks[CacheBlocks];
	};
}

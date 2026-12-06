// The real-time stretch, independent of FMOD: Paulstretch-style random-phase resynthesis
// that reads its source `stretch` times slower than it writes, forever (the source loops).
//
// Each output frame k: take a Hann-windowed slice of the source centred on the current read
// position, keep the magnitude spectrum, give every bin a random phase, inverse transform,
// window again and overlap-add at a hop of a quarter window. Phases come from a hash of
// (seed, frame, bin, stream), so a given seed and start position always sound the same.
#pragma once

#include "fft.h"
#include "source_audio.h"

#include <complex>
#include <cstdint>
#include <vector>

namespace stemstretch
{
	struct StretchParams
	{
		float stretch = 8.0f;   // output length / input length
		float window = 0.25f;   // seconds (rounded to a power of two in samples)
		float width = 1.0f;     // 0 = same phases in every channel (coherent), 1 = independent (classic)
		int seed = 1;
		float gainDb = 0.0f;
	};

	class StretchEngine
	{
	public:
		static constexpr int OutChannels = 2;

		void SetSampleRate(int rate) { sampleRate = rate; }
		int SampleRate() const { return sampleRate; }

		// The source must outlive its use; the engine never owns it.
		void SetSource(const SourceAudio* source);
		const SourceAudio* Source() const { return source; }

		void SetParams(const StretchParams& p) { params = p; }
		const StretchParams& Params() const { return params; }

		// Read position in source seconds. Setting it moves the next frame there.
		double PositionSeconds() const;
		void SetPositionSeconds(double seconds);

		// Start again from the beginning of the source with an empty overlap-add buffer.
		void Reset();

		// Writes frames * OutChannels interleaved samples.
		void Render(float* out, unsigned int frames);

		long long FramesGenerated() const { return frameIndex; }

	private:
		void Configure();
		void GenerateFrame();

		const SourceAudio* source = nullptr;
		StretchParams params;
		int sampleRate = 48000;

		// Built for the current window size.
		int windowSize = 0;
		int hop = 0;
		float frameGain = 1.0f;
		std::vector<float> window;
		Fft fft;
		std::vector<std::complex<float>> spectrum[OutChannels];
		std::vector<float> magnitude[OutChannels];

		// Overlap-add state.
		std::vector<float> accum;   // (windowSize + hop) * OutChannels, interleaved
		int ready = 0;              // finished samples at the front of accum
		int readyOffset = 0;        // how many of those have been handed out
		double readPos = 0.0;       // source frame at the centre of the next analysis window
		long long frameIndex = 0;
	};
}

// The real-time stretch, independent of FMOD: Paulstretch-style random-phase resynthesis
// that reads its source `stretch` times slower than it writes, forever (the source loops).
//
// Each output frame k: take a Hann-windowed slice of the source centred on the current read
// position, keep the magnitude spectrum, give every bin a random phase, inverse transform,
// window again and overlap-add at a hop of a quarter window. Phases come from a hash of
// (seed, band, frame, bin, stream), so a given seed and start position always sound the same.
//
// The same extensions as StemStretch's offline engine (stretch.py):
// - Multi-resolution: three bands with power-complementary crossovers an octave wide at 220 Hz
//   and 2.4 kHz, each stretched with its own window (about 1.6 s, 0.6 s and 0.2 s, to the
//   nearest power of two), so the bass is smooth and the top keeps its detail. Off, one band
//   uses the Window parameter (the classic algorithm).
// - Low and high cut: 4th-order Butterworth magnitudes on the spectrum.
// - Focus: bins near the pitch classes of a key (Tonic and Scale) or of the chord playing at
//   that point of the source (its own chroma, measured when the source loads) are kept and the
//   rest pulled down, with each frame's loudness restored. Fades out above 5 kHz so the air stays.
#pragma once

#include "fft.h"
#include "source_audio.h"

#include <complex>
#include <cstdint>
#include <memory>
#include <vector>

namespace stemstretch
{
	enum class FocusMode
	{
		Key = 0,
		Chord = 1
	};

	struct StretchParams
	{
		float stretch = 8.0f;   // output length / input length
		float window = 0.25f;   // seconds (rounded up to a power of two in samples), single band only
		float width = 1.0f;     // 0 = same phases in every channel (coherent), 1 = independent (classic)
		int seed = 1;
		float gainDb = 0.0f;
		bool multires = false;
		float lowCut = 0.0f;    // Hz, 0 = off
		float highCut = 0.0f;   // Hz, 0 = off
		float focus = 0.0f;     // 0..1
		FocusMode focusMode = FocusMode::Chord;
		int tonic = 0;          // 0 = C .. 11 = B
		int scale = 0;          // 0 = major, 1 = minor
		float focusCents = 30.0f;
	};

	// The source's chroma for chord focus: 12 values per hop, measured once when it loads.
	void ComputeChroma(SourceAudio& audio);

	class StretchEngine
	{
	public:
		static constexpr int OutChannels = 2;

		StretchEngine();
		~StretchEngine();

		void SetSampleRate(int rate) { sampleRate = rate; }
		int SampleRate() const { return sampleRate; }

		// The source must outlive its use; the engine never owns it.
		void SetSource(const SourceAudio* source);
		const SourceAudio* Source() const { return source; }

		void SetParams(const StretchParams& p) { params = p; }
		const StretchParams& Params() const { return params; }

		// Read position in source seconds. Setting it moves the next frames there.
		double PositionSeconds() const;
		void SetPositionSeconds(double seconds);

		// Start again from the beginning of the source with empty overlap-add buffers.
		void Reset();

		// Writes frames * OutChannels interleaved samples.
		void Render(float* out, unsigned int frames);

		long long FramesGenerated() const;
		int BandCount() const { return (int)bands.size(); }

	private:
		struct Band;

		void Configure();
		void PlaceBands(double positionFrames);
		void GenerateFrame(Band& band);
		void FocusWeights(const Band& band, float weights[12]) const;

		const SourceAudio* source = nullptr;
		StretchParams params;
		int sampleRate = 48000;

		// What the bands were built for; a change rebuilds them.
		struct Layout
		{
			int sampleRate = 0;
			bool multires = false;
			int singleSize = 0;
			float lowCut = -1.0f, highCut = -1.0f, focusCents = -1.0f;
			bool operator==(const Layout& o) const
			{
				return sampleRate == o.sampleRate && multires == o.multires && singleSize == o.singleSize && lowCut == o.lowCut
					&& highCut == o.highCut && focusCents == o.focusCents;
			}
		} layout;
		std::vector<std::unique_ptr<Band>> bands;
		int maxHalf = 0;
		double pendingPosition = 0.0; // source frames, applied when the bands are (re)built
	};
}

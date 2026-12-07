#include "stretch_engine.h"

#include <algorithm>
#include <cmath>

namespace stemstretch
{
	namespace
	{
		constexpr float Pi = 3.14159265358979323846f;

		// (crossover above this band in Hz or 0 for the top band, window seconds): StemStretch's DEFAULT_BANDS.
		struct BandSpec
		{
			double upperEdge;
			double windowSeconds;
		};
		constexpr BandSpec MultiresBands[] = {{220.0, 1.6}, {2400.0, 0.6}, {0.0, 0.2}};
		constexpr int MultiresBandCount = 3;

		constexpr int MajorScale[7] = {0, 2, 4, 5, 7, 9, 11};
		constexpr int MinorScale[7] = {0, 2, 3, 5, 7, 8, 10};

		// lowbias32 (Chris Wellons): a well-mixed 32-bit integer hash.
		inline uint32_t Hash32(uint32_t x)
		{
			x ^= x >> 16;
			x *= 0x7FEB352Du;
			x ^= x >> 15;
			x *= 0x846CA68Bu;
			x ^= x >> 16;
			return x;
		}

		inline float UniformPhase(uint32_t frameHash, uint32_t bin, uint32_t stream)
		{
			const uint32_t h = Hash32(frameHash ^ ((bin * 8u + stream) * 0x27D4EB2Fu));
			return (h * (1.0f / 4294967296.0f)) * (2.0f * Pi) - Pi;
		}

		int NextPowerOfTwo(int v)
		{
			int p = 256;
			while (p < v && p < (1 << 20))
			{
				p <<= 1;
			}
			return p;
		}

		int NearestPowerOfTwo(double v)
		{
			const int e = (int)std::lround(std::log2(std::max(256.0, v)));
			return 1 << std::min(e, 20);
		}

		// 0 below edge / 2^(octaves/2), 1 above edge * 2^(octaves/2), raised cosine between (log axis).
		double SmoothstepOctaves(double freq, double edge, double octaves)
		{
			double x = std::log2(std::max(freq, 1e-6) / edge) / octaves + 0.5;
			x = std::clamp(x, 0.0, 1.0);
			return 0.5 - 0.5 * std::cos(3.14159265358979323846 * x);
		}

		double CutMagnitude(double freq, double lowCut, double highCut)
		{
			double m = 1.0;
			const double f = std::max(freq, 1e-6);
			if (lowCut > 0.0)
			{
				m /= std::sqrt(1.0 + std::pow(lowCut / f, 8.0));
			}
			if (highCut > 0.0)
			{
				m /= std::sqrt(1.0 + std::pow(f / highCut, 8.0));
			}
			return m;
		}

		struct PitchBin
		{
			int pitchClass;
			float closeness; // 0..1 to the nearest equal-tempered pitch
			float applies;   // how much focus acts on this frequency
		};

		PitchBin PitchOf(double freq, double cents)
		{
			const double f = std::max(freq, 1e-6);
			const double midi = 69.0 + 12.0 * std::log2(f / 440.0);
			const double nearest = std::round(midi);
			const int pc = (((int)nearest % 12) + 12) % 12;
			const double dev = (midi - nearest) * 100.0 / std::max(cents, 1.0);
			PitchBin p;
			p.pitchClass = pc;
			p.closeness = (float)std::exp(-0.5 * dev * dev);
			p.applies = (float)(SmoothstepOctaves(freq, 35.0, 1.0) * (1.0 - SmoothstepOctaves(freq, 5000.0, 1.5)));
			return p;
		}

		// StemStretch's chord_weights: the strongest four pitch classes, weighted by the square root of their share.
		void ChordWeights(const float* chroma, float weights[12])
		{
			int order[12];
			for (int i = 0; i < 12; ++i)
			{
				order[i] = i;
			}
			std::sort(order, order + 12, [chroma](int a, int b) { return chroma[a] > chroma[b]; });
			const float top = chroma[order[0]];
			if (top <= 1e-12f)
			{
				std::fill(weights, weights + 12, 1.0f);
				return;
			}
			std::fill(weights, weights + 12, 0.0f);
			for (int i = 0; i < 4; ++i)
			{
				weights[order[i]] = std::sqrt(chroma[order[i]] / top);
			}
		}
	}

	struct StretchEngine::Band
	{
		uint32_t index = 0;
		int size = 0;
		int hop = 0;
		float frameGain = 1.0f;
		std::vector<float> window;
		std::vector<float> mask;          // size/2+1: crossover and cut magnitudes
		std::vector<PitchBin> pitch;      // size/2+1
		Fft fft;
		std::vector<std::complex<float>> spectrum[OutChannels];
		std::vector<float> magnitude[OutChannels];
		std::vector<float> slice;         // size: one channel of the source under the window
		std::vector<float> accum;         // (size + hop) * OutChannels, interleaved
		int ready = 0;                    // finished samples at the front of accum
		int readyOffset = 0;              // how many of those have been handed out
		double readPos = 0.0;             // source frame at the centre of the next analysis window
		long long frameIndex = 0;
	};

	void ComputeChroma(SourceAudio& audio)
	{
		audio.chroma.clear();
		audio.chromaHop = 0;
		if (audio.frames <= 0 || audio.channels <= 0 || audio.sampleRate <= 0)
		{
			return;
		}
		const int n = 8192;
		const int hop = std::max(1, audio.sampleRate / 10); // 0.1 s
		std::vector<float> window(n);
		for (int i = 0; i < n; ++i)
		{
			window[i] = 0.5f - 0.5f * std::cos(2.0f * Pi * i / n);
		}
		std::vector<PitchBin> pitch(n / 2 + 1);
		for (int b = 0; b <= n / 2; ++b)
		{
			pitch[b] = PitchOf((double)b * audio.sampleRate / n, 50.0);
		}
		Fft fft;
		fft.Resize(n);
		std::vector<std::complex<float>> s(n);
		const long long count = (audio.frames + hop - 1) / hop;
		audio.chroma.assign((size_t)count * 12, 0.0f);
		audio.chromaHop = hop;
		std::vector<float> mono(n), channel(n);
		for (long long k = 0; k < count; ++k)
		{
			const long long start = k * hop - n / 2;
			std::fill(mono.begin(), mono.end(), 0.0f);
			for (int c = 0; c < audio.channels; ++c)
			{
				audio.Read(start, n, c, channel.data()); // wraps at the ends, as the stretch does
				for (int i = 0; i < n; ++i)
				{
					mono[i] += channel[i];
				}
			}
			for (int i = 0; i < n; ++i)
			{
				s[i] = std::complex<float>(mono[i] * window[i], 0.0f);
			}
			fft.Transform(s.data(), false);
			float* out = &audio.chroma[(size_t)k * 12];
			for (int b = 1; b < n / 2; ++b)
			{
				const PitchBin& p = pitch[b];
				out[p.pitchClass] += std::norm(s[b]) * p.closeness * p.applies;
			}
		}
	}

	StretchEngine::StretchEngine() = default;
	StretchEngine::~StretchEngine() = default;

	void StretchEngine::SetSource(const SourceAudio* newSource)
	{
		const double position = PositionSeconds() * sampleRate;
		source = newSource;
		PlaceBands(position);
	}

	long long StretchEngine::FramesGenerated() const
	{
		return bands.empty() ? 0 : bands[0]->frameIndex;
	}

	double StretchEngine::PositionSeconds() const
	{
		if (sampleRate <= 0)
		{
			return 0.0;
		}
		// The biggest band's next frame is the current position (the others are placed against it).
		for (const auto& band : bands)
		{
			if (band->size / 2 == maxHalf)
			{
				return band->readPos / sampleRate;
			}
		}
		return pendingPosition / sampleRate;
	}

	void StretchEngine::SetPositionSeconds(double seconds)
	{
		PlaceBands(std::max(0.0, seconds) * sampleRate);
	}

	void StretchEngine::Reset()
	{
		for (auto& band : bands)
		{
			band->frameIndex = 0;
			band->ready = 0;
			band->readyOffset = 0;
			std::fill(band->accum.begin(), band->accum.end(), 0.0f);
		}
		PlaceBands(0.0);
	}

	// Every band's frame j comes out centred at output sample half + j * hop; a frame's input
	// centre is placed so that all bands map output time to the same input time, against the
	// biggest window (which starts at `positionFrames`).
	void StretchEngine::PlaceBands(double positionFrames)
	{
		pendingPosition = positionFrames;
		const double length = source && source->frames > 0 ? (double)source->frames : 0.0;
		const double stretch = std::max(1.0f, params.stretch);
		for (auto& band : bands)
		{
			double pos = positionFrames - (maxHalf - band->size / 2) / stretch;
			if (length > 0.0)
			{
				pos = std::fmod(pos, length);
				if (pos < 0.0)
				{
					pos += length;
				}
			}
			band->readPos = pos;
		}
	}

	void StretchEngine::Configure()
	{
		Layout wanted;
		wanted.sampleRate = sampleRate;
		wanted.multires = params.multires;
		wanted.singleSize = params.multires ? 0 : NextPowerOfTwo((int)std::lround(std::max(0.01f, params.window) * sampleRate));
		wanted.lowCut = std::max(0.0f, params.lowCut);
		wanted.highCut = std::max(0.0f, params.highCut);
		wanted.focusCents = std::clamp(params.focusCents, 1.0f, 200.0f);
		if (wanted == layout && !bands.empty())
		{
			return;
		}
		// A new layout starts fresh overlap-adds from the current position (a short gap at most,
		// only when the window, bands or cut change).
		const double position = bands.empty() ? pendingPosition : PositionSeconds() * sampleRate;
		layout = wanted;
		bands.clear();

		const int count = wanted.multires ? MultiresBandCount : 1;
		maxHalf = 0;
		for (int i = 0; i < count; ++i)
		{
			auto band = std::make_unique<Band>();
			band->index = (uint32_t)i;
			band->size = wanted.multires ? NearestPowerOfTwo(MultiresBands[i].windowSeconds * sampleRate) : wanted.singleSize;
			band->hop = band->size / 4;
			const int n = band->size;
			band->window.resize(n);
			double sumSquares = 0.0;
			for (int j = 0; j < n; ++j)
			{
				band->window[j] = 0.5f - 0.5f * std::cos(2.0f * Pi * j / n); // periodic Hann
				sumSquares += (double)band->window[j] * band->window[j];
			}
			// Random-phase frames add in power: analysis and synthesis windows plus the 4x overlap
			// give mean(w^2) * sum(w^2) / hop; dividing by sqrt of that keeps the output as loud
			// as the source. The 1/N undoes the unscaled inverse transform.
			band->frameGain = (float)(1.0 / std::sqrt(sumSquares / n * sumSquares / band->hop) / n);

			// Power-complementary crossover masks (squares sum to 1 across bands), then the cuts.
			band->mask.resize(n / 2 + 1);
			band->pitch.resize(n / 2 + 1);
			for (int b = 0; b <= n / 2; ++b)
			{
				const double f = (double)b * sampleRate / n;
				double m = 1.0;
				if (wanted.multires)
				{
					double parts[MultiresBandCount];
					double total = 0.0;
					for (int k = 0; k < MultiresBandCount; ++k)
					{
						double p = 1.0;
						if (k > 0)
						{
							p *= SmoothstepOctaves(f, MultiresBands[k - 1].upperEdge, 1.0);
						}
						if (k < MultiresBandCount - 1)
						{
							p *= 1.0 - SmoothstepOctaves(f, MultiresBands[k].upperEdge, 1.0);
						}
						parts[k] = p;
						total += p;
					}
					m = std::sqrt(parts[i] / (total > 0.0 ? total : 1.0));
				}
				band->mask[b] = (float)(m * CutMagnitude(f, wanted.lowCut, wanted.highCut));
				band->pitch[b] = PitchOf(f, wanted.focusCents);
			}

			band->fft.Resize(n);
			for (int c = 0; c < OutChannels; ++c)
			{
				band->spectrum[c].assign(n, {});
				band->magnitude[c].assign(n / 2 + 1, 0.0f);
			}
			band->slice.assign(n, 0.0f);
			band->accum.assign((size_t)(n + band->hop) * OutChannels, 0.0f);
			maxHalf = std::max(maxHalf, n / 2);
			bands.push_back(std::move(band));
		}
		PlaceBands(position);
	}

	void StretchEngine::FocusWeights(const Band& band, float weights[12]) const
	{
		if (params.focusMode == FocusMode::Key)
		{
			std::fill(weights, weights + 12, 0.0f);
			const int* steps = params.scale == 1 ? MinorScale : MajorScale;
			for (int i = 0; i < 7; ++i)
			{
				weights[(((params.tonic % 12) + 12) % 12 + steps[i]) % 12] = 1.0f;
			}
			return;
		}
		if (!source || source->chroma.empty() || source->chromaHop <= 0)
		{
			std::fill(weights, weights + 12, 1.0f); // nothing to go on
			return;
		}
		const long long frames = (long long)(source->chroma.size() / 12);
		const long long k = std::clamp((long long)(band.readPos / source->chromaHop), 0LL, frames - 1);
		ChordWeights(&source->chroma[(size_t)k * 12], weights);
	}

	void StretchEngine::GenerateFrame(Band& band)
	{
		const int n = band.size;
		const int half = n / 2;
		const long long length = source->frames;
		const int srcChannels = source->channels;
		const long long start = (long long)std::floor(band.readPos) - half;

		// Analysis: windowed slice (wrapping round the source) -> masked magnitudes.
		for (int c = 0; c < OutChannels; ++c)
		{
			const int sc = std::min(c, srcChannels - 1);
			std::complex<float>* s = band.spectrum[c].data();
			source->Read(start, n, sc, band.slice.data());
			for (int i = 0; i < n; ++i)
			{
				s[i] = std::complex<float>(band.slice[i] * band.window[i], 0.0f);
			}
			band.fft.Transform(s, false);
			for (int b = 0; b <= half; ++b)
			{
				band.magnitude[c][b] = std::abs(s[b]) * band.mask[b];
			}
		}

		// Focus: pull bins away from the key's or chord's pitch classes down, then restore the frame's power.
		const float focus = std::clamp(params.focus, 0.0f, 1.0f);
		if (focus > 0.0f)
		{
			float weights[12];
			FocusWeights(band, weights);
			double before = 0.0, after = 0.0;
			for (int b = 0; b <= half; ++b)
			{
				const PitchBin& p = band.pitch[b];
				const float a = p.applies * focus;
				const float fm = (1.0f - a) + a * weights[p.pitchClass] * p.closeness;
				for (int c = 0; c < OutChannels; ++c)
				{
					float& m = band.magnitude[c][b];
					before += (double)m * m;
					m *= fm;
					after += (double)m * m;
				}
			}
			const float comp = after > 1e-12 ? (float)std::min(4.0, std::sqrt(before / after)) : 1.0f;
			for (int c = 0; c < OutChannels; ++c)
			{
				for (int b = 0; b <= half; ++b)
				{
					band.magnitude[c][b] *= comp;
				}
			}
		}

		// Synthesis: shared random phases plus a per-channel offset scaled by width.
		const uint32_t seedHash = Hash32((uint32_t)params.seed * 0x9E3779B1u + 0x632BE5ABu);
		const uint32_t frameHash = Hash32(((uint32_t)band.frameIndex * 0x85EBCA77u + band.index * 0xC2B2AE3Du) ^ seedHash);
		const float width = std::clamp(params.width, 0.0f, 1.0f);
		const float gain = band.frameGain * std::pow(10.0f, params.gainDb / 20.0f);
		for (int c = 0; c < OutChannels; ++c)
		{
			std::complex<float>* s = band.spectrum[c].data();
			for (int b = 0; b <= half; ++b)
			{
				float phase = UniformPhase(frameHash, (uint32_t)b, 0) + width * UniformPhase(frameHash, (uint32_t)b, (uint32_t)c + 1);
				if (b == 0 || b == half)
				{
					phase = 0.0f; // the DC and Nyquist bins of a real signal are real
				}
				s[b] = std::polar(band.magnitude[c][b], phase);
			}
			for (int b = 1; b < half; ++b)
			{
				s[n - b] = std::conj(s[b]);
			}
			band.fft.Transform(s, true);
			float* acc = band.accum.data();
			for (int i = 0; i < n; ++i)
			{
				acc[(size_t)i * OutChannels + c] += s[i].real() * band.window[i] * gain;
			}
		}

		band.readPos += band.hop / std::max(1.0f, params.stretch);
		band.readPos = std::fmod(band.readPos, (double)length);
		++band.frameIndex;
	}

	void StretchEngine::Render(float* out, unsigned int frames)
	{
		std::fill(out, out + (size_t)frames * OutChannels, 0.0f);
		Configure();
		if (!source || source->channels <= 0 || source->frames < (long long)maxHalf * 2)
		{
			return;
		}
		for (auto& bandPtr : bands)
		{
			Band& band = *bandPtr;
			unsigned int written = 0;
			while (written < frames)
			{
				if (band.readyOffset >= band.ready)
				{
					// Drop the finished hop, then add the next frame; its first hop is then complete.
					if (band.ready > 0)
					{
						std::move(band.accum.begin() + (size_t)band.hop * OutChannels, band.accum.end(), band.accum.begin());
						std::fill(band.accum.end() - (size_t)band.hop * OutChannels, band.accum.end(), 0.0f);
					}
					GenerateFrame(band);
					band.ready = band.hop;
					band.readyOffset = 0;
				}
				const unsigned int take = std::min<unsigned int>(frames - written, (unsigned int)(band.ready - band.readyOffset));
				const float* src = band.accum.data() + (size_t)band.readyOffset * OutChannels;
				float* dst = out + (size_t)written * OutChannels;
				for (size_t i = 0; i < (size_t)take * OutChannels; ++i)
				{
					dst[i] += src[i];
				}
				band.readyOffset += (int)take;
				written += take;
			}
		}
	}
}

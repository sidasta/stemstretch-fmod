#include "stretch_engine.h"

#include <algorithm>
#include <cmath>

namespace stemstretch
{
	namespace
	{
		constexpr float Pi = 3.14159265358979323846f;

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
	}

	void StretchEngine::SetSource(const SourceAudio* newSource)
	{
		source = newSource;
		if (source && source->frames > 0)
		{
			readPos = std::fmod(readPos, (double)source->frames);
		}
	}

	double StretchEngine::PositionSeconds() const
	{
		return sampleRate > 0 ? readPos / sampleRate : 0.0;
	}

	void StretchEngine::SetPositionSeconds(double seconds)
	{
		readPos = std::max(0.0, seconds) * sampleRate;
		if (source && source->frames > 0)
		{
			readPos = std::fmod(readPos, (double)source->frames);
		}
	}

	void StretchEngine::Reset()
	{
		readPos = 0.0;
		frameIndex = 0;
		ready = 0;
		readyOffset = 0;
		std::fill(accum.begin(), accum.end(), 0.0f);
	}

	void StretchEngine::Configure()
	{
		const int wanted = NextPowerOfTwo((int)std::lround(std::max(0.01f, params.window) * sampleRate));
		if (wanted == windowSize)
		{
			return;
		}
		// A new window size starts a fresh overlap-add (a short gap at most, only when the window changes).
		windowSize = wanted;
		hop = windowSize / 4;
		window.resize(windowSize);
		double sumSquares = 0.0;
		for (int i = 0; i < windowSize; ++i)
		{
			window[i] = 0.5f - 0.5f * std::cos(2.0f * Pi * i / windowSize); // periodic Hann
			sumSquares += (double)window[i] * window[i];
		}
		// Random-phase frames add in power: analysis and synthesis windows plus the 4x overlap
		// give mean(w^2) * sum(w^2) / hop; dividing by sqrt of that keeps the output as loud
		// as the source. The 1/N undoes the unscaled inverse transform.
		const double meanSquare = sumSquares / windowSize;
		frameGain = (float)(1.0 / std::sqrt(meanSquare * sumSquares / hop) / windowSize);
		fft.Resize(windowSize);
		for (int c = 0; c < OutChannels; ++c)
		{
			spectrum[c].assign(windowSize, {});
			magnitude[c].assign(windowSize / 2 + 1, 0.0f);
		}
		accum.assign((size_t)(windowSize + hop) * OutChannels, 0.0f);
		ready = 0;
		readyOffset = 0;
	}

	void StretchEngine::GenerateFrame()
	{
		const int n = windowSize;
		const int half = n / 2;
		const long long length = source->frames;
		const int srcChannels = source->channels;
		const long long start = (long long)std::floor(readPos) - half;

		// Analysis: windowed slice (wrapping round the source) -> magnitudes.
		for (int c = 0; c < OutChannels; ++c)
		{
			const int sc = std::min(c, srcChannels - 1);
			std::complex<float>* s = spectrum[c].data();
			for (int i = 0; i < n; ++i)
			{
				long long idx = (start + i) % length;
				if (idx < 0)
				{
					idx += length;
				}
				s[i] = std::complex<float>(source->At(idx, sc) * window[i], 0.0f);
			}
			fft.Transform(s, false);
			for (int b = 0; b <= half; ++b)
			{
				magnitude[c][b] = std::abs(s[b]);
			}
		}

		// Synthesis: shared random phases plus a per-channel offset scaled by width.
		const uint32_t seedHash = Hash32((uint32_t)params.seed * 0x9E3779B1u + 0x632BE5ABu);
		const uint32_t frameHash = Hash32((uint32_t)frameIndex * 0x85EBCA77u ^ seedHash);
		const float width = std::clamp(params.width, 0.0f, 1.0f);
		const float gain = frameGain * std::pow(10.0f, params.gainDb / 20.0f);
		for (int c = 0; c < OutChannels; ++c)
		{
			std::complex<float>* s = spectrum[c].data();
			for (int b = 0; b <= half; ++b)
			{
				float phase = UniformPhase(frameHash, (uint32_t)b, 0) + width * UniformPhase(frameHash, (uint32_t)b, (uint32_t)c + 1);
				if (b == 0 || b == half)
				{
					phase = 0.0f; // the DC and Nyquist bins of a real signal are real
				}
				s[b] = std::polar(magnitude[c][b], phase);
			}
			for (int b = 1; b < half; ++b)
			{
				s[n - b] = std::conj(s[b]);
			}
			fft.Transform(s, true);
			float* acc = accum.data();
			for (int i = 0; i < n; ++i)
			{
				acc[(size_t)i * OutChannels + c] += s[i].real() * window[i] * gain;
			}
		}

		readPos += hop / std::max(1.0f, params.stretch);
		readPos = std::fmod(readPos, (double)length);
		++frameIndex;
	}

	void StretchEngine::Render(float* out, unsigned int frames)
	{
		Configure();
		if (!source || source->frames < windowSize || source->channels <= 0)
		{
			std::fill(out, out + (size_t)frames * OutChannels, 0.0f);
			return;
		}
		unsigned int written = 0;
		while (written < frames)
		{
			if (readyOffset >= ready)
			{
				// Drop the finished hop, then add the next frame; its first hop is then complete.
				if (ready > 0)
				{
					std::move(accum.begin() + (size_t)hop * OutChannels, accum.end(), accum.begin());
					std::fill(accum.end() - (size_t)hop * OutChannels, accum.end(), 0.0f);
				}
				GenerateFrame();
				ready = hop;
				readyOffset = 0;
			}
			const unsigned int take = std::min<unsigned int>(frames - written, (unsigned int)(ready - readyOffset));
			std::copy_n(accum.data() + (size_t)readyOffset * OutChannels, (size_t)take * OutChannels, out + (size_t)written * OutChannels);
			readyOffset += (int)take;
			written += take;
		}
	}
}

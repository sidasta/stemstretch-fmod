// Small iterative radix-2 complex FFT. Sizes must be powers of two.
// Kept dependency-free so the plug-in builds anywhere with a C++17 compiler.
#pragma once

#include <cmath>
#include <complex>
#include <vector>

namespace stemstretch
{
	class Fft
	{
	public:
		explicit Fft(int size = 0) { Resize(size); }

		void Resize(int size)
		{
			n = size;
			twiddle.resize(size / 2);
			for (int i = 0; i < size / 2; ++i)
			{
				const double a = -2.0 * 3.14159265358979323846 * i / size;
				twiddle[i] = std::complex<float>((float)std::cos(a), (float)std::sin(a));
			}
			reversed.resize(size);
			int bits = 0;
			while ((1 << bits) < size)
			{
				++bits;
			}
			for (int i = 0; i < size; ++i)
			{
				int r = 0;
				for (int b = 0; b < bits; ++b)
				{
					r |= ((i >> b) & 1) << (bits - 1 - b);
				}
				reversed[i] = r;
			}
		}

		int Size() const { return n; }

		// In place. inverse = true computes the unscaled inverse transform.
		void Transform(std::complex<float>* data, bool inverse) const
		{
			for (int i = 0; i < n; ++i)
			{
				if (i < reversed[i])
				{
					std::swap(data[i], data[reversed[i]]);
				}
			}
			for (int len = 2; len <= n; len <<= 1)
			{
				const int half = len / 2;
				const int step = n / len;
				for (int start = 0; start < n; start += len)
				{
					for (int j = 0; j < half; ++j)
					{
						std::complex<float> w = twiddle[j * step];
						if (inverse)
						{
							w = std::conj(w);
						}
						const std::complex<float> u = data[start + j];
						const std::complex<float> v = data[start + j + half] * w;
						data[start + j] = u + v;
						data[start + j + half] = u - v;
					}
				}
			}
		}

	private:
		int n = 0;
		std::vector<std::complex<float>> twiddle;
		std::vector<int> reversed;
	};
}

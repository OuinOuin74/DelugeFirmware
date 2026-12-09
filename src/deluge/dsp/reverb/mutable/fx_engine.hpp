// Copyright 2023 Katherine Whitlock
// Heavily based on Mutable Instrument's code, copyright 2014 Emilie Gillet
// Base class for building reverb.

#pragma once
#include "cosine_oscillator.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace deluge::dsp {
[[gnu::always_inline]] constexpr float OnePole(float& out, float in, float coefficient) {
	out += (coefficient) * ((in)-out);
	return out;
}

template <typename T = float>
[[gnu::always_inline]] constexpr T Interpolate(const T x0, const T x1, float fractional) {
	return static_cast<T>(x0 + (x1 - x0) * fractional);
}
} // namespace deluge::dsp

namespace deluge::dsp::reverb {
constexpr static int32_t TAIL = -1;

enum LFOIndex { LFO_1, LFO_2 };

class FxEngine {
public:
	/// The LFOs only step once every 32 frames, so configured frequencies are scaled by kLFOStride.
	constexpr static float kLFOStride = 32.0f;

	FxEngine(std::span<float> signal, std::array<float, 2> lfo_freqs)
	    : buffer_(signal), lfo_{{lfo_freqs[0] * kLFOStride, lfo_freqs[1] * kLFOStride}}, mask(buffer_.size() - 1) {};
	~FxEngine() = default;

	void Clear() {
		std::fill(buffer_.begin(), buffer_.end(), 0);
		write_ptr_ = 0;
	}

	[[gnu::always_inline]] void SetLFOFrequency(LFOIndex index, float frequency) {
		lfo_.SetFrequency(index, frequency * kLFOStride);
	}

	[[gnu::always_inline]] void Advance() {
		--write_ptr_;
		if (write_ptr_ < 0) {
			write_ptr_ += buffer_.size();
		}
		StepLFO();
	}

	[[gnu::always_inline]] float& at(size_t index) { return buffer_[(write_ptr_ + index) & mask]; }

	/// Reads the current value; stepping is Advance()'s job so modulated delay lines share one LFO step per frame.
	[[gnu::always_inline]] float LFO(LFOIndex lfo) {
		switch (lfo) {
		case LFO_1:
			return lfo_.values()[0];
		case LFO_2:
			return lfo_.values()[1];
		}
		__builtin_unreachable();
	}

private:
	[[gnu::always_inline]] void StepLFO() {
		if ((write_ptr_ & 31) == 0) {
			lfo_.Next();
		}
	}

	int32_t write_ptr_ = 0;
	std::span<float> buffer_;
	DualCosineOscillator lfo_;

	size_t mask;

public: /******************** INNER CLASSES ****************/
	class Context {
	public:
		[[gnu::always_inline]] [[nodiscard]] constexpr float Get() const { return accumulator_; }
		[[gnu::always_inline]] constexpr void Set(float value) { accumulator_ = value; }
		[[gnu::always_inline]] constexpr void Add(float value) { accumulator_ += value; }
		[[gnu::always_inline]] constexpr void Multiply(float value) { accumulator_ *= value; }
		[[gnu::always_inline]] constexpr void Reset() { Set(0); }

		[[gnu::always_inline]] constexpr void Lp(float& state, float coefficient) {
			accumulator_ = OnePole(state, accumulator_, coefficient);
		}

		[[gnu::always_inline]] constexpr void Hp(float& state, float coefficient) {
			accumulator_ -= OnePole(state, accumulator_, coefficient);
		}

	private:
		float accumulator_ = 0.f;
	};

	struct DelayLine {
		DelayLine(size_t length) : length(length){};

		// Store and Fetch
		[[gnu::always_inline]] void Process(Context& c, size_t offset = 0) {
			this->at(offset) = c.Get();
			c.Set(this->at(length - offset));
		}

		[[gnu::always_inline]] float& at(int32_t index) {
			if (index == TAIL) {
				index = length - 1;
			}
			return engine_->at(this->base + index);
		}

		[[gnu::always_inline]] float Read(int32_t offset) {
			// STATIC_ASSERT(d.base + d.length <= size, delay_memory_full);
			return this->at(offset);
		}

		[[gnu::always_inline]] float Interpolate(float offset) {
			auto offset_integral = static_cast<int32_t>(offset);
			float offset_fractional = offset - static_cast<float>(offset_integral);
			const float a = this->at(offset_integral);
			const float b = this->at(offset_integral + 1);
			return dsp::Interpolate(a, b, offset_fractional);
		}

		/// writes to the delayline
		[[gnu::always_inline]] void Write(int32_t offset, float value) { this->at(offset) = value; }

	public:
		const size_t length = 0;
		size_t base = 0;
		FxEngine* engine_ = nullptr;
	};

	struct AllPass : public DelayLine {
		AllPass(size_t length) : DelayLine(length){};

		[[gnu::always_inline]] float Read(Context& c, int32_t offset, float scale) {
			const float r = DelayLine::Read(offset);
			c.Add(r * scale);
			return r;
		}

		// inline float Read(Context& c, float scale) { return Read(c, scale); }

		[[gnu::always_inline]] void Write(Context& c, int32_t offset, float scale) {
			DelayLine::Write(offset, c.Get());
			c.Multiply(scale);
		}

		[[gnu::always_inline]] void Write(Context& c, float scale) { Write(c, (int32_t)0, scale); }

		[[gnu::always_inline]] void Write(Context& c, int32_t offset, float scale, float input) {
			Write(c, offset, scale);
			c.Add(input);
		}

		[[gnu::always_inline]] void Write(Context& c, float scale, float input) { Write(c, 0, scale, input); }

		/** @brief Can be used in place of any AllPass::Read calls */
		[[gnu::always_inline]] float Interpolate(Context& c, float offset, float scale) {
			// STATIC_ASSERT(d.base + d.length <= size, delay_memory_full);
			const float r = DelayLine::Interpolate(offset);
			c.Add(r * scale);
			return r;
		}

		[[gnu::always_inline]] float Interpolate(Context& c, float offset, LFOIndex index, float amplitude,
		                                         float scale) {
			offset += amplitude * this->engine_->LFO(index);
			return Interpolate(c, offset, scale);
		}

		[[gnu::always_inline]] void ProcessInterpolate(Context& c, float offset, LFOIndex index, float amplitude,
		                                               float scale) {
			const float read = this->Interpolate(c, offset, index, amplitude, scale);
			this->Write(c, 0, -scale, read);
		}

		// Simple Schroeder allpass section
		//
		//        ------[*-scale]-----,
		//       |    -----------     ∨
		//  ---+-'-->| Delayline |--,-+--->
		//     ∧      -----------   |
		//     '------[*scale]------
		//
		[[gnu::always_inline]] void Process(Context& c, float scale) {
			const float head = c.Get();
			const float tail = this->at(TAIL);

			const float feedback = head + (tail * scale);
			this->at(0) = feedback; // feedback into delayline

			const float feedforward = (feedback * -scale) + tail;
			c.Set(feedforward); // output into pipeline

			// c.Add(tail * scale);
			// this->at(0) = c.Get();

			// c.Multiply(-scale);
			// c.Add(tail);
		}
	};

	static void ConstructTopology(FxEngine& e, std::initializer_list<DelayLine*> delays) {
		size_t base = 0;
		for (DelayLine* d : delays) {
			d->engine_ = &e;
			d->base = base;
			base += d->length + 1;
		}
	}
};

} // namespace deluge::dsp::reverb

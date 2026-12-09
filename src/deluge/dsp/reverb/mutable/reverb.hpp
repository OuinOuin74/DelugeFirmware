// Copyright 2023 Katherine Whitlock
// Copyright 2014 Emilie Gillet
// Reverb.

#pragma once
#include "definitions_cxx.hpp"
#include "dsp/reverb/base.hpp"
#include "dsp/util.hpp"
#include "fx_engine.hpp"
#include <array>
#include <limits>

namespace deluge::dsp::reverb {

class Mutable : public Base {
	constexpr static size_t kBufferSize = 32768;

public:
	Mutable() {
		// Construct the Griesinger / Dattorro reverb topology once at initialization
		FxEngine::ConstructTopology(engine_, {
		                                         &ap1_, &ap2_, &ap3_, &ap4_, //<
		                                         &dap1a_, &dap1b_, &del1_,   //<
		                                         &dap2a_, &dap2b_, &del2_,   //<
		                                     });
	}

	~Mutable() override = default;

	void process(std::span<int32_t> in, std::span<StereoSample> output) override;

	inline void Clear() {
		engine_.Clear();
		lp_decay_1_ = 0.f;
		lp_decay_2_ = 0.f;
		hp_l_ = 0.f;
		hp_r_ = 0.f;
	}

	static constexpr float kOutputGain = 15.f * 4294967296.f;
	static constexpr float kReverbTimeMin = 0.01f;
	static constexpr float kReverbTimeMax = 0.98f;
	static constexpr float kWidthMin = 0.1f;
	static constexpr float kWidthMax = 0.9f;
	static constexpr float kLpMin = 0.01f;
	static constexpr float kLpMax = 1.f;

	// Reverb Base Overrides
	void setRoomSize(float value) override {
		reverb_time_ = util::map(value, 0.f, 1.f, kReverbTimeMin, kReverbTimeMax);
	}
	[[nodiscard]] float getRoomSize() const override {
		return util::map(reverb_time_, kReverbTimeMin, kReverbTimeMax, 0.f, 1.f);
	};

	void setDamping(float value) override {
		lp_val_ = value;
		const float damping = std::clamp(std::log2((value * 50.f) + 1.f) / 5.7f, 0.f, 1.f);
		lp_ = util::map(1.f - damping, 0.f, 1.f, kLpMin, kLpMax);
	}
	[[nodiscard]] float getDamping() const override { return lp_val_; }

	void setWidth(float value) override { diffusion_ = util::map(value, 0.f, 1.f, kWidthMin, kWidthMax); }
	[[nodiscard]] float getWidth() const override { return util::map(diffusion_, kWidthMin, kWidthMax, 0.f, 1.f); };

	void setHPF(float f) {
		hp_cutoff_val_ = f;
		hp_cutoff_ = calcFilterCutoff(f);
	}

	[[nodiscard]] float getHPF() const { return hp_cutoff_val_; }

private:
	static constexpr float sample_rate = kSampleRate;

	std::array<float, kBufferSize> buffer_{};
	FxEngine engine_{buffer_, {0.5f / sample_rate, 0.3f / sample_rate}};

	// Pre-constructed Griesinger / Dattorro delay line topology
	FxEngine::AllPass ap1_{150};
	FxEngine::AllPass ap2_{214};
	FxEngine::AllPass ap3_{319};
	FxEngine::AllPass ap4_{527};

	FxEngine::AllPass dap1a_{2182};
	FxEngine::AllPass dap1b_{2690};
	FxEngine::AllPass del1_{4501};

	FxEngine::AllPass dap2a_{2525};
	FxEngine::AllPass dap2b_{2197};
	FxEngine::AllPass del2_{6312};

	float input_gain_ = 0.2;

	// size
	float reverb_time_ = 0.665f;

	// width
	float diffusion_ = 0.625f;

	// damping
	float lp_{0.7f};
	float lp_val_{0.7f};

	// These are the state variables for the low-pass filters
	float lp_decay_1_{0};
	float lp_decay_2_{0};

	// High-pass
	float hp_cutoff_val_{0.f};
	// corresponds to 20Hz
	float hp_cutoff_{calcFilterCutoff(0)};
	float hp_l_{0.0}; // HP state variable
	float hp_r_{0.0}; // HP state variable
};

} // namespace deluge::dsp::reverb

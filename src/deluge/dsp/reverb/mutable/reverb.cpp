// Copyright 2023 Katherine Whitlock
// Copyright 2014 Emilie Gillet
// Mutable Instruments reverb processing (compiled in deluge_dsp with -marm -finline-functions).

#include "dsp/reverb/mutable/reverb.hpp"

namespace deluge::dsp::reverb {

[[gnu::hot]] void Mutable::process(std::span<int32_t> in, std::span<StereoSample> output) {
	// Precomputed scaling constants avoid per-sample float division in the audio loop
	constexpr float kInvMaxInt32 = 1.0f / static_cast<float>(std::numeric_limits<int32_t>::max());
	constexpr float kOutScale = static_cast<float>(std::numeric_limits<uint32_t>::max()) * 0xF;

	FxEngine::Context c;

	const float kap = diffusion_;
	const float klp = lp_;
	const float krt = reverb_time_;
	const float hp_cutoff = hp_cutoff_;
	const int32_t panLeft = getPanLeft();
	const int32_t panRight = getPanRight();

	float lp_1 = lp_decay_1_;
	float lp_2 = lp_decay_2_;
	float hp_l = hp_l_;
	float hp_r = hp_r_;

	const int32_t* __restrict__ inPtr = in.data();
	StereoSample* __restrict__ outPtr = output.data();
	const size_t numFrames = in.size();

	for (size_t frame = 0; frame < numFrames; frame++) {
		engine_.Advance();

		const float input_sample = static_cast<float>(inPtr[frame]) * kInvMaxInt32;
		c.Set(input_sample);

		// Diffuse through 4 allpasses.
		ap1_.Process(c, kap);
		ap2_.Process(c, kap);
		ap3_.Process(c, kap);
		ap4_.Process(c, kap);
		const float apout = c.Get();

		// Main reverb loop (right channel).
		c.Set(apout);
		del2_.Interpolate(c, 6261.0f, LFO_2, 50.0f, krt);
		c.Lp(lp_1, klp);
		dap1a_.Process(c, -kap);
		dap1b_.Process(c, kap);
		del1_.Write(c, 2.0f);
		float wet = c.Get();
		dsp::OnePole(hp_r, wet, hp_cutoff);
		wet -= hp_r;
		const auto output_right = static_cast<int32_t>(wet * kOutScale);

		// Main reverb loop (left channel).
		c.Set(apout);
		del1_.Interpolate(c, 4460.0f, LFO_1, 40.0f, krt);
		c.Lp(lp_2, klp);
		dap2a_.Process(c, -kap);
		dap2b_.Process(c, kap);
		del2_.Write(c, 2.0f);
		wet = c.Get();
		dsp::OnePole(hp_l, wet, hp_cutoff);
		wet -= hp_l;
		const auto output_left = static_cast<int32_t>(wet * kOutScale);

		// Mix into output buffer
		StereoSample& s = outPtr[frame];
		s.l += multiply_32x32_rshift32_rounded(output_left, panLeft);
		s.r += multiply_32x32_rshift32_rounded(output_right, panRight);
	}

	lp_decay_1_ = lp_1;
	lp_decay_2_ = lp_2;
	hp_l_ = hp_l;
	hp_r_ = hp_r;
}

} // namespace deluge::dsp::reverb

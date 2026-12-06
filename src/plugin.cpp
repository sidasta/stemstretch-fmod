// StemStretch as an FMOD plug-in instrument (a generator DSP, FMOD 2.04 plug-in SDK).
//
// Parameters (names are identifiers in FMOD Studio projects: never rename them):
//   Source    data   the stem to stretch (the spike reads WAV); dropped onto the instrument in Studio
//   Stretch   float  output length / input length
//   Window    float  analysis window, seconds
//   Width     float  0 = coherent stereo, 1 = classic Paulstretch (independent channels)
//   Seed      int    random-phase seed: the same seed and start give the same sound
//   Position  float  read position in the source, seconds (set to jump; read to see where it is)
//   Gain      float  dB
//
// Threading: FMOD calls setparameterdata from the API/loading thread and process from the
// mixer thread. A new source is published through an atomic pointer and picked up at the
// start of the next process call; the one it replaces is freed by the next data call or on release.

#include "stretch_engine.h"

#include <fmod.h>
#include <fmod_dsp.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#ifdef _WIN32
#define STEMSTRETCH_EXPORT __declspec(dllexport)
#else
#define STEMSTRETCH_EXPORT __attribute__((visibility("default")))
#endif

namespace
{
	using stemstretch::SourceAudio;
	using stemstretch::StretchEngine;
	using stemstretch::StretchParams;

	enum Param
	{
		PARAM_SOURCE,
		PARAM_STRETCH,
		PARAM_WINDOW,
		PARAM_WIDTH,
		PARAM_SEED,
		PARAM_POSITION,
		PARAM_GAIN,
		PARAM_COUNT
	};

	struct Instance
	{
		StretchEngine engine;
		std::atomic<SourceAudio*> pending{nullptr};
		std::atomic<SourceAudio*> retired{nullptr};
		SourceAudio* current = nullptr;
		std::atomic<float> stretch{8.0f}, window{0.25f}, width{1.0f}, gainDb{0.0f};
		std::atomic<int> seed{1};
		std::atomic<double> requestedPosition{-1.0};
		std::atomic<double> position{0.0};
		std::atomic<bool> resetRequested{false};
		std::mutex dataLock; // serialises data calls with each other (never taken by the mixer)
	};

	Instance* Get(FMOD_DSP_STATE* state)
	{
		return static_cast<Instance*>(state->plugindata);
	}

	void FreeSource(std::atomic<SourceAudio*>& slot)
	{
		delete slot.exchange(nullptr);
	}

	FMOD_RESULT F_CALL Create(FMOD_DSP_STATE* state)
	{
		Instance* inst = new Instance();
		state->plugindata = inst;
		int rate = 48000;
		FMOD_DSP_GETSAMPLERATE(state, &rate);
		inst->engine.SetSampleRate(rate);
		FMOD_DSP_SETOUTPUTFORMAT(state, StretchEngine::OutChannels, FMOD_SPEAKERMODE_STEREO);
		return FMOD_OK;
	}

	FMOD_RESULT F_CALL Release(FMOD_DSP_STATE* state)
	{
		Instance* inst = Get(state);
		FreeSource(inst->pending);
		FreeSource(inst->retired);
		delete inst->current;
		delete inst;
		return FMOD_OK;
	}

	FMOD_RESULT F_CALL Reset(FMOD_DSP_STATE* state)
	{
		Get(state)->resetRequested = true;
		return FMOD_OK;
	}

	FMOD_RESULT F_CALL Process(FMOD_DSP_STATE* state, unsigned int length, const FMOD_DSP_BUFFER* /*in*/, const FMOD_DSP_BUFFER* out)
	{
		Instance* inst = Get(state);
		if (SourceAudio* fresh = inst->pending.exchange(nullptr))
		{
			if (SourceAudio* old = inst->retired.exchange(inst->current))
			{
				delete old; // only if the data thread hasn't collected the previous one yet
			}
			inst->current = fresh;
			inst->engine.SetSource(fresh);
		}
		if (inst->resetRequested.exchange(false))
		{
			inst->engine.Reset();
		}
		const double jump = inst->requestedPosition.exchange(-1.0);
		if (jump >= 0.0)
		{
			inst->engine.SetPositionSeconds(jump);
		}
		StretchParams p;
		p.stretch = inst->stretch;
		p.window = inst->window;
		p.width = inst->width;
		p.seed = inst->seed;
		p.gainDb = inst->gainDb;
		inst->engine.SetParams(p);

		if (out->numchannels == StretchEngine::OutChannels)
		{
			inst->engine.Render(out->buffer, length);
		}
		else
		{
			// Unexpected layout: render stereo and fold into what the mixer gave us.
			static thread_local std::vector<float> scratch;
			scratch.resize((size_t)length * StretchEngine::OutChannels);
			inst->engine.Render(scratch.data(), length);
			for (unsigned int i = 0; i < length; ++i)
			{
				const float l = scratch[i * 2], r = scratch[i * 2 + 1];
				for (int c = 0; c < out->numchannels; ++c)
				{
					out->buffer[(size_t)i * out->numchannels + c] = out->numchannels == 1 ? 0.5f * (l + r) : (c % 2 ? r : l);
				}
			}
		}
		inst->position = inst->engine.PositionSeconds();
		return FMOD_OK;
	}

	FMOD_RESULT F_CALL SetFloat(FMOD_DSP_STATE* state, int index, float value)
	{
		Instance* inst = Get(state);
		switch (index)
		{
		case PARAM_STRETCH: inst->stretch = value; return FMOD_OK;
		case PARAM_WINDOW: inst->window = value; return FMOD_OK;
		case PARAM_WIDTH: inst->width = value; return FMOD_OK;
		case PARAM_POSITION: inst->requestedPosition = value; return FMOD_OK;
		case PARAM_GAIN: inst->gainDb = value; return FMOD_OK;
		}
		return FMOD_ERR_INVALID_PARAM;
	}

	FMOD_RESULT F_CALL GetFloat(FMOD_DSP_STATE* state, int index, float* value, char* text)
	{
		Instance* inst = Get(state);
		float v;
		switch (index)
		{
		case PARAM_STRETCH: v = inst->stretch; break;
		case PARAM_WINDOW: v = inst->window; break;
		case PARAM_WIDTH: v = inst->width; break;
		case PARAM_POSITION: v = (float)inst->position.load(); break;
		case PARAM_GAIN: v = inst->gainDb; break;
		default: return FMOD_ERR_INVALID_PARAM;
		}
		if (value)
		{
			*value = v;
		}
		if (text)
		{
			std::snprintf(text, FMOD_DSP_GETPARAM_VALUESTR_LENGTH, "%.2f", v);
		}
		return FMOD_OK;
	}

	FMOD_RESULT F_CALL SetInt(FMOD_DSP_STATE* state, int index, int value)
	{
		if (index != PARAM_SEED)
		{
			return FMOD_ERR_INVALID_PARAM;
		}
		Get(state)->seed = value;
		return FMOD_OK;
	}

	FMOD_RESULT F_CALL GetInt(FMOD_DSP_STATE* state, int index, int* value, char* text)
	{
		if (index != PARAM_SEED)
		{
			return FMOD_ERR_INVALID_PARAM;
		}
		const int v = Get(state)->seed;
		if (value)
		{
			*value = v;
		}
		if (text)
		{
			std::snprintf(text, FMOD_DSP_GETPARAM_VALUESTR_LENGTH, "%d", v);
		}
		return FMOD_OK;
	}

	FMOD_RESULT F_CALL SetData(FMOD_DSP_STATE* state, int index, void* data, unsigned int length)
	{
		if (index != PARAM_SOURCE)
		{
			return FMOD_ERR_INVALID_PARAM;
		}
		Instance* inst = Get(state);
		std::lock_guard<std::mutex> lock(inst->dataLock);
		FreeSource(inst->retired);
		if (!data || length == 0)
		{
			return FMOD_OK;
		}
		SourceAudio* audio = new SourceAudio();
		std::string error;
		if (!stemstretch::DecodeWav(static_cast<const unsigned char*>(data), length, *audio, error))
		{
			FMOD_DSP_LOG(state, FMOD_DEBUG_LEVEL_ERROR, "StemStretch::SetData", "Source rejected: %s", error.c_str());
			delete audio;
			return FMOD_ERR_FORMAT;
		}
		stemstretch::Resample(*audio, inst->engine.SampleRate());
		audio->raw.assign(static_cast<unsigned char*>(data), static_cast<unsigned char*>(data) + length);
		delete inst->pending.exchange(audio);
		return FMOD_OK;
	}

	FMOD_RESULT F_CALL GetData(FMOD_DSP_STATE* state, int index, void** data, unsigned int* length, char* text)
	{
		if (index != PARAM_SOURCE)
		{
			return FMOD_ERR_INVALID_PARAM;
		}
		Instance* inst = Get(state);
		std::lock_guard<std::mutex> lock(inst->dataLock);
		SourceAudio* audio = inst->pending.load();
		if (!audio)
		{
			audio = inst->current; // read without the mixer's involvement; it only changes on a data call
		}
		if (data)
		{
			*data = audio ? audio->raw.data() : nullptr;
		}
		if (length)
		{
			*length = audio ? (unsigned int)audio->raw.size() : 0;
		}
		if (text)
		{
			if (audio)
			{
				std::snprintf(text, FMOD_DSP_GETPARAM_VALUESTR_LENGTH, "%.1f s, %d ch", (double)audio->frames / audio->sampleRate, audio->channels);
			}
			else
			{
				std::snprintf(text, FMOD_DSP_GETPARAM_VALUESTR_LENGTH, "no source");
			}
		}
		return FMOD_OK;
	}

	FMOD_DSP_PARAMETER_DESC* Descriptions()
	{
		static FMOD_DSP_PARAMETER_DESC descs[PARAM_COUNT];
		static bool built = false;
		if (!built)
		{
			FMOD_DSP_DECLARE_PARAMDESC_DATA(source, "Source", "The stem to stretch (WAV)", FMOD_DSP_PARAMETER_DATA_TYPE_USER);
			FMOD_DSP_DECLARE_PARAMDESC_FLOAT(stretch, "Stretch", "Output length / input length", "x", 1.0f, 100.0f, 8.0f);
			FMOD_DSP_DECLARE_PARAMDESC_FLOAT(window, "Window", "Analysis window", "s", 0.02f, 4.0f, 0.25f);
			FMOD_DSP_DECLARE_PARAMDESC_FLOAT(width, "Width", "0 = coherent stereo, 1 = independent channels", "", 0.0f, 1.0f, 1.0f);
			FMOD_DSP_DECLARE_PARAMDESC_INT(seed, "Seed", "Random-phase seed", "", 0, 1000000, 1, false);
			FMOD_DSP_DECLARE_PARAMDESC_FLOAT(position, "Position", "Read position in the source", "s", 0.0f, 36000.0f, 0.0f);
			FMOD_DSP_DECLARE_PARAMDESC_FLOAT(gain, "Gain", "Output gain", "dB", -60.0f, 12.0f, 0.0f);
			descs[PARAM_SOURCE] = source;
			descs[PARAM_STRETCH] = stretch;
			descs[PARAM_WINDOW] = window;
			descs[PARAM_WIDTH] = width;
			descs[PARAM_SEED] = seed;
			descs[PARAM_POSITION] = position;
			descs[PARAM_GAIN] = gain;
			// Linear mappings: Studio stores each float instance with a curve from the 0-1 control
			// range to the parameter's range, and a linear one is just (0, min) to (1, max).
			for (Param p : {PARAM_STRETCH, PARAM_WINDOW, PARAM_WIDTH, PARAM_POSITION, PARAM_GAIN})
			{
				descs[p].floatdesc.mapping_type = FMOD_DSP_PARAMETER_FLOAT_MAPPING_TYPE_LINEAR;
			}
			built = true;
		}
		return descs;
	}
}

extern "C" STEMSTRETCH_EXPORT FMOD_DSP_DESCRIPTION* F_CALL FMODGetDSPDescription()
{
	static FMOD_DSP_PARAMETER_DESC* pointers[PARAM_COUNT];
	static FMOD_DSP_DESCRIPTION desc;
	static bool built = false;
	if (!built)
	{
		FMOD_DSP_PARAMETER_DESC* descs = Descriptions();
		for (int i = 0; i < PARAM_COUNT; ++i)
		{
			pointers[i] = &descs[i];
		}
		std::memset(&desc, 0, sizeof(desc));
		desc.pluginsdkversion = FMOD_PLUGIN_SDK_VERSION;
		std::strncpy(desc.name, "StemStretch", sizeof(desc.name) - 1);
		desc.version = 0x00000100; // 0.1.0 (spike)
		desc.mode = FMOD_DSP_MODE_GENERATOR;
		desc.inchannels = 0;
		desc.outchannels = StretchEngine::OutChannels;
		desc.create = Create;
		desc.release = Release;
		desc.reset = Reset;
		desc.process = Process;
		desc.numparameters = PARAM_COUNT;
		desc.paramdesc = pointers;
		desc.setparameterfloat = SetFloat;
		desc.setparameterint = SetInt;
		desc.setparameterdata = SetData;
		desc.getparameterfloat = GetFloat;
		desc.getparameterint = GetInt;
		desc.getparameterdata = GetData;
		built = true;
	}
	return &desc;
}

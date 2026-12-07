// StemStretch as an FMOD plug-in instrument (a generator DSP, FMOD 2.04 plug-in SDK).
//
// Parameters (names are identifiers in FMOD Studio projects: never rename them):
//   Source    data   the stem to stretch (Ogg Vorbis, a StemStretch .sstem, or WAV); dropped onto the instrument in Studio
//   Stretch   float  output length / input length
//   Window    float  analysis window, seconds
//   Width     float  0 = coherent stereo, 1 = classic Paulstretch (independent channels)
//   Seed      int    random-phase seed: the same seed and start give the same sound
//   Position  float  read position in the source, seconds (set to jump; read to see where it is)
//   Gain      float  dB
//   Multires  bool   three bands, each with its own window (Window is then unused)
//   LowCut    float  Hz, 0 = off
//   HighCut   float  Hz, 0 = off
//   Focus     float  0..1, pull the spectrum toward the key's or chord's pitch classes
//   FocusMode int    Key or Chord (the source's own chroma)
//   Tonic     int    C..B, for Key
//   Scale     int    Major or Minor, for Key
//   FocusCents float width of the kept region round each pitch
//
// New parameters only ever go on the end: Studio stores instances by index.
//
// Threading: FMOD calls setparameterdata from the API/loading thread and process from the
// mixer thread. A new source is published through an atomic pointer and picked up at the
// start of the next process call; the one it replaces is freed by the next data call or on release.

#include "stretch_engine.h"
#include "vorbis_stream.h"

#include <fmod.h>
#include <fmod_dsp.h>

#include <atomic>
#include <cmath>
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
		PARAM_MULTIRES,
		PARAM_LOWCUT,
		PARAM_HIGHCUT,
		PARAM_FOCUS,
		PARAM_FOCUSMODE,
		PARAM_TONIC,
		PARAM_SCALE,
		PARAM_FOCUSCENTS,
		PARAM_COUNT
	};

	struct Instance
	{
		StretchEngine engine;
		std::atomic<SourceAudio*> pending{nullptr};
		std::atomic<SourceAudio*> retired{nullptr};
		SourceAudio* current = nullptr;
		std::atomic<float> stretch{8.0f}, window{0.25f}, width{1.0f}, gainDb{0.0f};
		std::atomic<float> lowCut{0.0f}, highCut{0.0f}, focus{0.0f}, focusCents{30.0f};
		std::atomic<int> seed{1}, focusMode{1}, tonic{0}, scale{0};
		std::atomic<bool> multires{true};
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
		p.multires = inst->multires;
		p.lowCut = inst->lowCut;
		p.highCut = inst->highCut;
		p.focus = inst->focus;
		p.focusMode = inst->focusMode == 0 ? stemstretch::FocusMode::Key : stemstretch::FocusMode::Chord;
		p.tonic = inst->tonic;
		p.scale = inst->scale;
		p.focusCents = inst->focusCents;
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
		case PARAM_LOWCUT: inst->lowCut = value; return FMOD_OK;
		case PARAM_HIGHCUT: inst->highCut = value; return FMOD_OK;
		case PARAM_FOCUS: inst->focus = value; return FMOD_OK;
		case PARAM_FOCUSCENTS: inst->focusCents = value; return FMOD_OK;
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
		case PARAM_LOWCUT: v = inst->lowCut; break;
		case PARAM_HIGHCUT: v = inst->highCut; break;
		case PARAM_FOCUS: v = inst->focus; break;
		case PARAM_FOCUSCENTS: v = inst->focusCents; break;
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

	const char* const FocusModeNames[] = {"Key", "Chord"};
	const char* const TonicNames[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	const char* const ScaleNames[] = {"Major", "Minor"};

	std::atomic<int>* IntSlot(Instance* inst, int index)
	{
		switch (index)
		{
		case PARAM_SEED: return &inst->seed;
		case PARAM_FOCUSMODE: return &inst->focusMode;
		case PARAM_TONIC: return &inst->tonic;
		case PARAM_SCALE: return &inst->scale;
		}
		return nullptr;
	}

	FMOD_RESULT F_CALL SetInt(FMOD_DSP_STATE* state, int index, int value)
	{
		std::atomic<int>* slot = IntSlot(Get(state), index);
		if (!slot)
		{
			return FMOD_ERR_INVALID_PARAM;
		}
		*slot = value;
		return FMOD_OK;
	}

	FMOD_RESULT F_CALL GetInt(FMOD_DSP_STATE* state, int index, int* value, char* text)
	{
		std::atomic<int>* slot = IntSlot(Get(state), index);
		if (!slot)
		{
			return FMOD_ERR_INVALID_PARAM;
		}
		const int v = *slot;
		if (value)
		{
			*value = v;
		}
		if (text)
		{
			const char* name = nullptr;
			if (index == PARAM_FOCUSMODE && v >= 0 && v < 2) name = FocusModeNames[v];
			if (index == PARAM_TONIC && v >= 0 && v < 12) name = TonicNames[v];
			if (index == PARAM_SCALE && v >= 0 && v < 2) name = ScaleNames[v];
			if (name)
			{
				std::snprintf(text, FMOD_DSP_GETPARAM_VALUESTR_LENGTH, "%s", name);
			}
			else
			{
				std::snprintf(text, FMOD_DSP_GETPARAM_VALUESTR_LENGTH, "%d", v);
			}
		}
		return FMOD_OK;
	}

	FMOD_RESULT F_CALL SetBool(FMOD_DSP_STATE* state, int index, FMOD_BOOL value)
	{
		if (index != PARAM_MULTIRES)
		{
			return FMOD_ERR_INVALID_PARAM;
		}
		Get(state)->multires = value != 0;
		return FMOD_OK;
	}

	FMOD_RESULT F_CALL GetBool(FMOD_DSP_STATE* state, int index, FMOD_BOOL* value, char* text)
	{
		if (index != PARAM_MULTIRES)
		{
			return FMOD_ERR_INVALID_PARAM;
		}
		const bool v = Get(state)->multires;
		if (value)
		{
			*value = v ? 1 : 0;
		}
		if (text)
		{
			std::snprintf(text, FMOD_DSP_GETPARAM_VALUESTR_LENGTH, "%s", v ? "On" : "Off");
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
		// Keep the bytes first: a Vorbis source decodes from them in place for as long as it plays.
		audio->raw.assign(static_cast<unsigned char*>(data), static_cast<unsigned char*>(data) + length);
		std::string error;
		if (!stemstretch::DecodeSource(audio->raw.data(), audio->raw.size(), *audio, error))
		{
			FMOD_DSP_LOG(state, FMOD_DEBUG_LEVEL_ERROR, "StemStretch::SetData", "Source rejected: %s", error.c_str());
			delete audio;
			return FMOD_ERR_FORMAT;
		}
		stemstretch::Resample(*audio, inst->engine.SampleRate());
		if (audio->chroma.empty())
		{
			stemstretch::ComputeChroma(*audio);
		}
		else
		{
			audio->chromaHop = (int)std::lround(audio->chromaHopSeconds * audio->sampleRate);
		}
		if (audio->vorbis)
		{
			// Decode the start and the end now, on this thread, not in the mixer: the first frames'
			// windows reach back round the loop to the end (the longest window is about 1.4 s).
			const long long reach = (long long)(audio->vorbis->SampleRate() * 3.0);
			audio->vorbis->Prewarm(0, reach);
			audio->vorbis->Prewarm(audio->vorbis->Frames() - reach, reach);
		}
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
			FMOD_DSP_DECLARE_PARAMDESC_DATA(source, "Source", "The stem to stretch (Ogg Vorbis, .sstem or WAV)", FMOD_DSP_PARAMETER_DATA_TYPE_USER);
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
			FMOD_DSP_DECLARE_PARAMDESC_BOOL(multires, "Multires", "Three bands, each with its own window (Window unused)", nullptr, true);
			FMOD_DSP_DECLARE_PARAMDESC_FLOAT(lowCut, "LowCut", "Low cut (0 = off)", "Hz", 0.0f, 2000.0f, 0.0f);
			FMOD_DSP_DECLARE_PARAMDESC_FLOAT(highCut, "HighCut", "High cut (0 = off)", "Hz", 0.0f, 20000.0f, 0.0f);
			FMOD_DSP_DECLARE_PARAMDESC_FLOAT(focus, "Focus", "Pull the spectrum toward the key's or chord's pitches", "", 0.0f, 1.0f, 0.0f);
			FMOD_DSP_DECLARE_PARAMDESC_INT(focusMode, "FocusMode", "Key, or the chord playing in the source", "", 0, 1, 1, false);
			focusMode.intdesc.valuenames = FocusModeNames;
			FMOD_DSP_DECLARE_PARAMDESC_INT(tonic, "Tonic", "The key's tonic, for Key focus", "", 0, 11, 0, false);
			tonic.intdesc.valuenames = TonicNames;
			FMOD_DSP_DECLARE_PARAMDESC_INT(scale, "Scale", "The key's scale, for Key focus", "", 0, 1, 0, false);
			scale.intdesc.valuenames = ScaleNames;
			FMOD_DSP_DECLARE_PARAMDESC_FLOAT(focusCents, "FocusCents", "Width kept round each pitch", "cents", 5.0f, 100.0f, 30.0f);
			descs[PARAM_MULTIRES] = multires;
			descs[PARAM_LOWCUT] = lowCut;
			descs[PARAM_HIGHCUT] = highCut;
			descs[PARAM_FOCUS] = focus;
			descs[PARAM_FOCUSMODE] = focusMode;
			descs[PARAM_TONIC] = tonic;
			descs[PARAM_SCALE] = scale;
			descs[PARAM_FOCUSCENTS] = focusCents;
			// Linear mappings: Studio stores each float instance with a curve from the 0-1 control
			// range to the parameter's range, and a linear one is just (0, min) to (1, max).
			for (Param p : {PARAM_STRETCH, PARAM_WINDOW, PARAM_WIDTH, PARAM_POSITION, PARAM_GAIN, PARAM_LOWCUT, PARAM_HIGHCUT, PARAM_FOCUS, PARAM_FOCUSCENTS})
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
		std::snprintf(desc.name, sizeof(desc.name), "%s", "StemStretch");
		desc.version = 0x00000300; // 0.3: Ogg Vorbis sources, decoded as they play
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
		desc.setparameterbool = SetBool;
		desc.setparameterdata = SetData;
		desc.getparameterfloat = GetFloat;
		desc.getparameterint = GetInt;
		desc.getparameterbool = GetBool;
		desc.getparameterdata = GetData;
		built = true;
	}
	return &desc;
}

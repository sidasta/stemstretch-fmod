// Headless test harness: runs FMOD in non-real-time mode (WAVWRITER_NRT) and writes the
// mix to a WAV, so the plug-in can be checked without a sound card, a window or FMOD Studio.
//
//   harness core   <plugin.dll> <source.wav> <out.wav> <seconds> [stretch] [width] [window] [Name=value ...]
//       Loads the plug-in into FMOD Core, hands it the WAV as its Source data, plays it. Any other
//       parameter can be set by name (Multires=0, Focus=0.8, FocusMode=0, Tonic=9, LowCut=60 ...).
//   harness studio <plugin.dll> <bank dir> <event path> <out.wav> <seconds>
//       Loads the plug-in and every bank in the folder into the Studio API and plays the
//       event: the Source data comes from the bank. With the same stretch, width, window and
//       seed, its output matches `harness core` on the same WAV sample for sample (after the
//       event's start latency), which is how the spike checked the bank data and restarts.

#include <fmod.hpp>
#include <fmod_errors.h>
#include <fmod_studio.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
	constexpr int Rate = 48000;
	constexpr unsigned int Block = 1024;

	void Check(FMOD_RESULT r, const char* what)
	{
		if (r != FMOD_OK)
		{
			std::fprintf(stderr, "%s failed: %s\n", what, FMOD_ErrorString(r));
			std::exit(1);
		}
	}

	std::vector<char> ReadFile(const std::string& path)
	{
		std::ifstream f(path, std::ios::binary);
		if (!f)
		{
			std::fprintf(stderr, "can't read %s\n", path.c_str());
			std::exit(1);
		}
		return std::vector<char>(std::istreambuf_iterator<char>(f), {});
	}

	// Walks the DSP graph upstream from a node (a plug-in instrument feeds its track's group).
	FMOD::DSP* FindInGraph(FMOD::DSP* node, int depth)
	{
		if (!node || depth > 400)
		{
			return nullptr;
		}
		char name[64] = {};
		if (node->getInfo(name, nullptr, nullptr, nullptr) == FMOD_OK && std::strcmp(name, "StemStretch") == 0)
		{
			return node;
		}
		int inputs = 0;
		node->getNumInputs(&inputs);
		for (int i = 0; i < inputs; ++i)
		{
			FMOD::DSP* in = nullptr;
			if (node->getInput(i, &in, nullptr) == FMOD_OK)
			{
				if (FMOD::DSP* found = FindInGraph(in, depth + 1))
				{
					return found;
				}
			}
		}
		return nullptr;
	}

	FMOD::DSP* FindPlugin(FMOD::ChannelGroup* group)
	{
		FMOD::DSP* head = nullptr;
		if (group->getDSP(FMOD_CHANNELCONTROL_DSP_HEAD, &head) != FMOD_OK)
		{
			return nullptr;
		}
		return FindInGraph(head, 0);
	}

	// Sets a parameter by its name, whatever its type.
	void SetNamed(FMOD::DSP* dsp, const char* assignment)
	{
		const char* eq = std::strchr(assignment, '=');
		if (!eq)
		{
			std::fprintf(stderr, "expected Name=value, got %s\n", assignment);
			std::exit(2);
		}
		const std::string name(assignment, eq - assignment);
		const char* value = eq + 1;
		int count = 0;
		dsp->getNumParameters(&count);
		for (int i = 0; i < count; ++i)
		{
			FMOD_DSP_PARAMETER_DESC* desc = nullptr;
			if (dsp->getParameterInfo(i, &desc) != FMOD_OK || name != desc->name)
			{
				continue;
			}
			switch (desc->type)
			{
			case FMOD_DSP_PARAMETER_TYPE_FLOAT: Check(dsp->setParameterFloat(i, (float)std::atof(value)), name.c_str()); break;
			case FMOD_DSP_PARAMETER_TYPE_INT: Check(dsp->setParameterInt(i, std::atoi(value)), name.c_str()); break;
			case FMOD_DSP_PARAMETER_TYPE_BOOL: Check(dsp->setParameterBool(i, std::atoi(value) != 0), name.c_str()); break;
			default: std::fprintf(stderr, "%s can't be set from the command line\n", name.c_str()); std::exit(2);
			}
			return;
		}
		std::fprintf(stderr, "no parameter named %s\n", name.c_str());
		std::exit(2);
	}

	int RunCore(int argc, char** argv)
	{
		if (argc < 6)
		{
			return 2;
		}
		const std::string plugin = argv[2], source = argv[3], out = argv[4];
		const double seconds = std::atof(argv[5]);
		const float stretch = argc > 6 ? (float)std::atof(argv[6]) : 8.0f;
		const float width = argc > 7 ? (float)std::atof(argv[7]) : 1.0f;
		const float window = argc > 8 ? (float)std::atof(argv[8]) : 0.25f;

		FMOD::System* sys = nullptr;
		Check(FMOD::System_Create(&sys), "System_Create");
		Check(sys->setOutput(FMOD_OUTPUTTYPE_WAVWRITER_NRT), "setOutput");
		Check(sys->setSoftwareFormat(Rate, FMOD_SPEAKERMODE_STEREO, 0), "setSoftwareFormat");
		Check(sys->setDSPBufferSize(Block, 4), "setDSPBufferSize");
		Check(sys->init(32, FMOD_INIT_NORMAL, (void*)out.c_str()), "init");
		unsigned int handle = 0;
		Check(sys->loadPlugin(plugin.c_str(), &handle), "loadPlugin");
		FMOD::DSP* dsp = nullptr;
		Check(sys->createDSPByPlugin(handle, &dsp), "createDSPByPlugin");
		std::vector<char> bytes = ReadFile(source);
		Check(dsp->setParameterData(0, bytes.data(), (unsigned int)bytes.size()), "setParameterData(Source)");
		Check(dsp->setParameterFloat(1, stretch), "Stretch");
		Check(dsp->setParameterFloat(3, width), "Width");
		Check(dsp->setParameterFloat(2, window), "Window");
		for (int a = 9; a < argc; ++a)
		{
			SetNamed(dsp, argv[a]);
		}
		char info[64] = {};
		void* d = nullptr;
		unsigned int len = 0;
		dsp->getParameterData(0, &d, &len, info, sizeof(info));
		std::printf("source: %s (%u bytes)\n", info, len);
		FMOD::Channel* channel = nullptr;
		Check(sys->playDSP(dsp, nullptr, false, &channel), "playDSP");
		const long long blocks = (long long)(seconds * Rate / Block);
		for (long long b = 0; b < blocks; ++b)
		{
			Check(sys->update(), "update");
		}
		float pos = 0;
		dsp->getParameterFloat(5, &pos, nullptr, 0);
		std::printf("rendered %.1f s, read position %.2f s\n", seconds, pos);
		dsp->release();
		sys->release();
		return 0;
	}

	int RunStudio(int argc, char** argv)
	{
		if (argc < 7)
		{
			return 2;
		}
		const std::string plugin = argv[2], bankDir = argv[3], eventPath = argv[4], out = argv[5];
		const double seconds = std::atof(argv[6]);

		FMOD::Studio::System* studio = nullptr;
		Check(FMOD::Studio::System::create(&studio), "Studio::System::create");
		FMOD::System* core = nullptr;
		Check(studio->getCoreSystem(&core), "getCoreSystem");
		Check(core->setOutput(FMOD_OUTPUTTYPE_WAVWRITER_NRT), "setOutput");
		Check(core->setSoftwareFormat(Rate, FMOD_SPEAKERMODE_STEREO, 0), "setSoftwareFormat");
		Check(core->setDSPBufferSize(Block, 4), "setDSPBufferSize");
		unsigned int handle = 0;
		Check(core->loadPlugin(plugin.c_str(), &handle), "loadPlugin");
		Check(studio->initialize(64, FMOD_STUDIO_INIT_SYNCHRONOUS_UPDATE, FMOD_INIT_NORMAL, (void*)out.c_str()), "initialize");
		for (const auto& entry : std::filesystem::directory_iterator(bankDir))
		{
			if (entry.path().extension() == ".bank")
			{
				FMOD::Studio::Bank* bank = nullptr;
				Check(studio->loadBankFile(entry.path().string().c_str(), FMOD_STUDIO_LOAD_BANK_NORMAL, &bank), entry.path().filename().string().c_str());
				std::printf("loaded %s (%lld bytes)\n", entry.path().filename().string().c_str(), (long long)entry.file_size());
			}
		}
		FMOD::Studio::EventDescription* desc = nullptr;
		Check(studio->getEvent(eventPath.c_str(), &desc), "getEvent");
		FMOD::Studio::EventInstance* inst = nullptr;
		Check(desc->createInstance(&inst), "createInstance");
		Check(inst->start(), "start");
		const long long blocks = (long long)(seconds * Rate / Block);
		const long long every = (long long)(10.0 * Rate / Block);
		FMOD::DSP* dsp = nullptr;
		float lastPos = -1;
		int jumpsBack = 0;
		for (long long b = 0; b < blocks; ++b)
		{
			Check(studio->update(), "update");
			if (!dsp)
			{
				FMOD::ChannelGroup* group = nullptr;
				if (inst->getChannelGroup(&group) == FMOD_OK && group)
				{
					dsp = FindPlugin(group);
					if (dsp)
					{
						char info[64] = {};
						void* d = nullptr;
						unsigned int len = 0;
						dsp->getParameterData(0, &d, &len, info, sizeof(info));
						float stretch = 0;
						dsp->getParameterFloat(1, &stretch, nullptr, 0);
						std::printf("plug-in found after %.2f s: source %s (%u bytes), stretch %.1f\n", (double)b * Block / Rate, info, len, stretch);
					}
				}
			}
			if (dsp)
			{
				float pos = 0;
				dsp->getParameterFloat(5, &pos, nullptr, 0);
				if (lastPos >= 0 && pos + 0.5f < lastPos)
				{
					++jumpsBack;
					std::printf("  position jumped back %.2f -> %.2f at %.1f s\n", lastPos, pos, (double)b * Block / Rate);
				}
				lastPos = pos;
				if (b % every == 0)
				{
					FMOD_STUDIO_PLAYBACK_STATE state;
					inst->getPlaybackState(&state);
					int timeline = 0;
					inst->getTimelinePosition(&timeline);
					std::printf("  t=%6.1f s  read position %7.2f s  timeline %d ms  state %d\n", (double)b * Block / Rate, pos, timeline, (int)state);
				}
			}
		}
		if (dsp)
		{
			std::printf("rendered %.1f s; position jumped back %d times\n", seconds, jumpsBack);
		}
		else
		{
			// Studio doesn't expose an instrument's DSP through the event's channel group graph, so
			// the position can't be read here; compare the output with `harness core` instead (a
			// restart would make it diverge).
			std::printf("rendered %.1f s; the plug-in's DSP isn't reachable from the event, so no position readout\n", seconds);
		}
		studio->release();
		return 0;
	}
}

int main(int argc, char** argv)
{
	int r = 2;
	if (argc > 1 && std::strcmp(argv[1], "core") == 0)
	{
		r = RunCore(argc, argv);
	}
	else if (argc > 1 && std::strcmp(argv[1], "studio") == 0)
	{
		r = RunStudio(argc, argv);
	}
	if (r == 2)
	{
		std::fprintf(stderr, "usage:\n  harness core <plugin> <source.wav> <out.wav> <seconds> [stretch] [width] [window]\n"
			"  harness studio <plugin> <bank dir> <event path> <out.wav> <seconds>\n");
	}
	return r;
}

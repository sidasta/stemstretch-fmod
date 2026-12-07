// Fills a fresh test project (made by VP's Tools/Audio/new_fmod_project.py) with StemStretch
// plug-in instruments, headless:
//   fmodstudiocl -script studio/populate_test.js studio/TestProject/StretchTest.fspro
// Expects the plug-in in TestProject/Plugins/ and the stem at TestProject/Assets/stem.wav.
// The stem is a DataFile asset that each instrument's Source parameter references (Studio's
// "file reference" mode for plug-in data), so the project XML holds a link, not the bytes.
//
// Events (all in bank:/Lounge, 2D, on the master bus), each one group track with one
// StemStretch instrument from 0 to 10 s whose Source data is the stem's bytes:
//   event:/LoopAsync     asynchronous instrument under a loop region over 0-10 s
//   event:/LoopSync      synchronous instrument under the same loop region (the control)
//   event:/SustainAsync  asynchronous instrument with a sustain point at 5 s

var project = studio.project;
var workspace = project.workspace;
var projectDir = project.filePath.replace(/[\\\/][^\\\/]*$/, "");
var stemAssetPath = "stem.wav"; // relative to the project's Assets folder

function fail(message)
{
	throw new Error(message);
}

var bank = project.lookup("bank:/Lounge");
if (!bank)
{
	bank = project.create("Bank");
	bank.name = "Lounge";
	bank.folder = workspace.masterBankFolder;
}

var stem = null;
workspace.masterAssetFolder.assets.forEach(function (a) { if (a.isOfType("DataFile") && a.assetPath === stemAssetPath) stem = a; });
if (!stem)
{
	stem = project.create("DataFile");
	stem.assetPath = stemAssetPath;
}
console.log("data file: " + stem.assetPath + " " + stem.id);

// The plug-in's parameters in its own order: [class, name, default, float range or int range].
var StemStretchParams = [
	["DataPluginParameter", "Source"],
	["FloatPluginParameter", "Stretch", 8, [1, 100]],
	["FloatPluginParameter", "Window", 0.25, [0.02, 4]],
	["FloatPluginParameter", "Width", 1, [0, 1]],
	["IntPluginParameter", "Seed", 1, [0, 1000000]],
	["FloatPluginParameter", "Position", 0, [0, 36000]],
	["FloatPluginParameter", "Gain", 0, [-60, 12]],
	["BoolPluginParameter", "Multires", true],
	["FloatPluginParameter", "LowCut", 0, [0, 2000]],
	["FloatPluginParameter", "HighCut", 0, [0, 20000]],
	["FloatPluginParameter", "Focus", 0, [0, 1]],
	["IntPluginParameter", "FocusMode", 1, [0, 1]],
	["IntPluginParameter", "Tonic", 0, [0, 11]],
	["IntPluginParameter", "Scale", 0, [0, 1]],
	["FloatPluginParameter", "FocusCents", 30, [5, 100]],
];

// Gives a StemStretch instrument every parameter it lacks, on the end (an instrument made for an
// older plug-in has a prefix of the list). Studio refuses to build an instance whose parameters
// don't match the plug-in's: same order, an int's range as the plug-in's, a float's curve from
// the 0-1 control to its range (the plug-in's floats are linear).
function ensureStemStretchParams(plugin, stem)
{
	var have = plugin.pluginParameters.length;
	for (var i = 0; i < have; ++i)
	{
		if (plugin.pluginParameters[i].name !== StemStretchParams[i][1])
		{
			throw new Error("StemStretch instrument parameter " + i + " is " + plugin.pluginParameters[i].name + ", expected " + StemStretchParams[i][1]);
		}
	}
	for (var j = have; j < StemStretchParams.length; ++j)
	{
		var spec = StemStretchParams[j];
		var p = project.create(spec[0]);
		p.name = spec[1];
		if (spec[0] === "DataPluginParameter")
		{
			p.referenceableData = stem;
		}
		else
		{
			p.value = spec[2];
		}
		if (spec[0] === "FloatPluginParameter")
		{
			p.curve = "{(0.000000," + spec[3][0].toFixed(6) + ")(1.000000," + spec[3][1].toFixed(6) + ")}";
		}
		if (spec[0] === "IntPluginParameter")
		{
			p.minimumValue = spec[3][0];
			p.maximumValue = spec[3][1];
		}
		plugin.relationships.pluginParameters.add(p);
	}
	return StemStretchParams.length - have;
}

function makeEvent(name, async, marker)
{
	if (project.lookup("event:/" + name))
	{
		console.log("event:/" + name + " exists");
		return;
	}
	var event = workspace.addEvent(name, false);
	var track = event.addGroupTrack("Stem");
	var sound = track.addSound(event.timeline, "PluginSound", 0, 10);
	sound.isAsync = async;
	var plugin = project.create("Plugin");
	plugin.identifier = "StemStretch";
	sound.plugin = plugin;
	ensureStemStretchParams(plugin, stem);
	if (marker === "loop")
	{
		var region = project.create("LoopRegion");
		region.position = 0;
		region.length = 10;
		region.timeline = event.timeline;
		region.markerTrack = event.markerTracks[0];
	}
	else
	{
		event.markerTracks[0].addSustainPoint(5);
	}
	event.relationships.banks.add(bank);
	console.log("made event:/" + name + " (async " + async + ", " + marker + ")");
}

makeEvent("LoopAsync", true, "loop");
makeEvent("LoopSync", false, "loop");
makeEvent("SustainAsync", true, "sustain");

if (!project.save())
{
	fail("save failed");
}
console.log("saved");

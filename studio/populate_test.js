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

// A float parameter's curve maps the control's 0-1 range to the parameter's range; the
// plug-in's float parameters are linear, so it is (0, min) to (1, max).
function curve(min, max)
{
	return "{(0.000000," + min.toFixed(6) + ")(1.000000," + max.toFixed(6) + ")}";
}

function addParam(plugin, cls, name, value, range)
{
	var p = project.create(cls);
	p.name = name;
	if (value !== undefined)
	{
		p.value = value;
	}
	if (range)
	{
		p.curve = curve(range[0], range[1]);
	}
	plugin.relationships.pluginParameters.add(p);
	return p;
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
	// One parameter object per DSP parameter, in the plug-in's own order (the relationship is ordered).
	var source = addParam(plugin, "DataPluginParameter", "Source", undefined);
	source.referenceableData = stem;
	addParam(plugin, "FloatPluginParameter", "Stretch", 8, [1, 100]);
	addParam(plugin, "FloatPluginParameter", "Window", 0.25, [0.02, 4]);
	addParam(plugin, "FloatPluginParameter", "Width", 1, [0, 1]);
	var seed = addParam(plugin, "IntPluginParameter", "Seed", 1);
	seed.minimumValue = 0; // an int parameter's range must match the plug-in's
	seed.maximumValue = 1000000;
	addParam(plugin, "FloatPluginParameter", "Position", 0, [0, 36000]);
	addParam(plugin, "FloatPluginParameter", "Gain", 0, [-60, 12]);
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
	console.log("made event:/" + name + " (async " + async + ", " + marker + "), source param bytes " + plugin.pluginParameters[0].value.length);
}

makeEvent("LoopAsync", true, "loop");
makeEvent("LoopSync", false, "loop");
makeEvent("SustainAsync", true, "sustain");

if (!project.save())
{
	fail("save failed");
}
console.log("saved");

// FMOD Studio deck layout for the StemStretch plug-in instrument. Ships next to stemstretch.dll.
studio.plugins.registerPluginDescription("StemStretch", {
	companyName: "StemStretch",
	productName: "StemStretch",
	parameters: {
		"Source": { displayName: "Stem" },
		"Stretch": { displayName: "Stretch" },
		"Window": { displayName: "Window" },
		"Width": { displayName: "Width" },
		"Seed": { displayName: "Seed" },
		"Position": { displayName: "Start" },
		"Gain": { displayName: "Gain" },
		"Multires": { displayName: "Multires" },
		"LowCut": { displayName: "Low cut" },
		"HighCut": { displayName: "High cut" },
		"Focus": { displayName: "Focus" },
		"FocusMode": { displayName: "Focus on" },
		"Tonic": { displayName: "Key" },
		"Scale": { displayName: "Scale" },
		"FocusCents": { displayName: "Focus width" },
	},
	deckUi: {
		deckWidgetType: studio.ui.deckWidgetType.Layout,
		layout: studio.ui.layoutType.HBoxLayout,
		spacing: 12,
		items: [
			{ deckWidgetType: studio.ui.deckWidgetType.DataDrop, binding: "Source", fileNameFilters: "*.ogg *.sstem *.wav", minimumWidth: 160 },
			{
				deckWidgetType: studio.ui.deckWidgetType.Layout,
				layout: studio.ui.layoutType.VBoxLayout,
				items: [
					{ deckWidgetType: studio.ui.deckWidgetType.Button, binding: "Multires" },
					{ deckWidgetType: studio.ui.deckWidgetType.NumberBox, binding: "Seed" },
					{ deckWidgetType: studio.ui.deckWidgetType.NumberBox, binding: "Position" },
				],
			},
			{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "Stretch", color: "#3b6fd8" },
			{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "Window" },
			{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "Width" },
			{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "LowCut" },
			{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "HighCut" },
			{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "Gain" },
			{
				deckWidgetType: studio.ui.deckWidgetType.Layout,
				layout: studio.ui.layoutType.VBoxLayout,
				items: [
					{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "Focus", color: "#d8a03b" },
					{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "FocusCents" },
				],
			},
			{
				deckWidgetType: studio.ui.deckWidgetType.Layout,
				layout: studio.ui.layoutType.VBoxLayout,
				items: [
					{ deckWidgetType: studio.ui.deckWidgetType.DropDown, binding: "FocusMode" },
					{ deckWidgetType: studio.ui.deckWidgetType.DropDown, binding: "Tonic" },
					{ deckWidgetType: studio.ui.deckWidgetType.DropDown, binding: "Scale" },
				],
			},
		],
	},
});

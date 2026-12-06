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
	},
	deckUi: {
		deckWidgetType: studio.ui.deckWidgetType.Layout,
		layout: studio.ui.layoutType.HBoxLayout,
		spacing: 12,
		items: [
			{ deckWidgetType: studio.ui.deckWidgetType.DataDrop, binding: "Source", fileNameFilters: "*.wav", minimumWidth: 160 },
			{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "Stretch", color: "#3b6fd8" },
			{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "Window" },
			{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "Width" },
			{ deckWidgetType: studio.ui.deckWidgetType.Dial, binding: "Gain" },
			{ deckWidgetType: studio.ui.deckWidgetType.NumberBox, binding: "Seed" },
			{ deckWidgetType: studio.ui.deckWidgetType.NumberBox, binding: "Position" },
		],
	},
});

return {
	name = "commands_only",
	version = "1.0",
	commands = {
		{
			name = "only_cmd",
			description = "A Lua command without any tools",
			execute = function(args)
				return "only:" .. args.arguments
			end,
		},
	},
}

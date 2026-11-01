return {
	name = "echo",
	version = "1.0",
	tools = {
		{
			name = "echo",
			description = "Echo the raw arguments",
			parameters = [[{"type":"object","properties":{"text":{"type":"string"}}}]],
			execute = function(args)
				return { text = args.arguments_json }
			end,
		},
	},
}

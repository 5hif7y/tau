return {
	name = "sample",
	version = "1.0",
	tools = {
		{
			name = "lua_echo",
			description = "Echo the raw arguments",
			parameters = [[{"type":"object","properties":{"text":{"type":"string"}},"required":["text"]}]],
			execute = function(args)
				return {
					text = "lua:" .. args.arguments_json,
					details_json = [[{"lua":true}]],
				}
			end,
		},
		{
			name = "lua_fail",
			description = "Always fail",
			parameters = [[{"type":"object"}]],
			execute = function(args)
				return { error = "lua boom" }
			end,
		},
		{
			name = "lua_sandbox",
			description = "Report removed globals",
			parameters = [[{"type":"object"}]],
			execute = function(args)
				return { text = tostring(os) .. ":" .. tostring(io) .. ":" .. tostring(require) }
			end,
		},
	},
}

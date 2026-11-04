return {
	name = "limits",
	version = "1.0",
	tools = {
		{
			name = "lua_cpu",
			description = "Loop forever",
			parameters = [[{"type":"object"}]],
			execute = function(args)
				while true do
				end
			end,
		},
		{
			name = "lua_cpu_pcall",
			description = "Try to hide a CPU loop behind pcall",
			parameters = [[{"type":"object"}]],
			execute = function(args)
				while true do
					pcall(function()
						while true do
						end
					end)
				end
			end,
		},
		{
			name = "lua_memory",
			description = "Try to allocate past the memory quota",
			parameters = [[{"type":"object"}]],
			execute = function(args)
				local value = string.rep("x", 4 * 1024 * 1024)
				return { text = tostring(#value) }
			end,
		},
		{
			name = "lua_pcall",
			description = "Check normal pcall and xpcall behavior",
			parameters = [[{"type":"object"}]],
			execute = function(args)
				local ok = pcall(function()
					error("boom")
				end)
				local ok2, detail = xpcall(function()
					error("xpcall boom")
				end, function(err)
					return "handled"
				end)
				local ok3, one, two = pcall(function()
					return 1, 2
				end)
				local ok4, four, five = xpcall(function(a, b)
					return a, b
				end, function()
					return "unused"
				end, "x", "y")
				return {
					text = "pcall:" .. tostring(ok) .. ":" .. tostring(ok2) .. ":" ..
						tostring(detail) .. ":" .. tostring(ok3) .. ":" .. tostring(one) ..
						":" .. tostring(two) .. ":" .. tostring(ok4) .. ":" .. tostring(four) ..
						":" .. tostring(five),
				}
			end,
		},
		{
			name = "lua_ok",
			description = "Report that the state is still usable",
			parameters = [[{"type":"object"}]],
			execute = function(args)
				return { text = "ok" }
			end,
		},
		{
			name = "lua_cpu_xpcall",
			description = "Try to hide a CPU loop behind xpcall",
			parameters = [[{"type":"object"}]],
			execute = function(args)
				while true do
					local ok = xpcall(function()
						while true do
						end
					end, function(err)
						return "handled"
					end)
					if ok then
						return { text = "escaped" }
					end
				end
			end,
		},
	},
	commands = {
		{
			name = "lua_cmd_cpu",
			description = "Loop forever from a command",
			execute = function(args)
				while true do
				end
			end,
		},
	},
}

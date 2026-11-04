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
				return {
					text = tostring(os) .. ":" .. tostring(io) .. ":" .. tostring(require) ..
						":" .. tostring(load) .. ":" .. tostring(coroutine) ..
						":" .. tostring(string.dump) .. ":" .. type(print),
				}
			end,
		},
		{
			name = "lua_ui",
			description = "Exercise the extension UI helpers",
			parameters = [[{"type":"object"}]],
			execute = function(args)
				local available = args.ui.available
				local choice = args.ui.select("Pick", { "one", "two" }, 0)
				local confirmed = args.ui.confirm("Continue?", "Confirm")
				local input = args.ui.input("Name", "placeholder")
				local editor = args.ui.editor("Edit", "prefill")
				local timed_out = args.ui.select("Timeout", { "one", "two" }, 200)
				args.ui.notify("chosen " .. tostring(choice), "warning")
				args.ui.set_status("lua", "ready")
				args.ui.set_widget("lua", { "a", "b" }, true)
				args.ui.set_title("lua title")
				args.ui.set_editor_text("lua editor")
				return {
					text = tostring(available) .. ":" .. tostring(choice) .. ":" ..
						tostring(confirmed) .. ":" .. tostring(input) .. ":" .. tostring(editor) ..
						":" .. tostring(timed_out),
				}
			end,
		},
	},
	commands = {
		{
			name = "lua_cmd",
			description = "Return a prompt from a Lua command",
			execute = function(args)
				return { prompt = "lua-cmd:" .. args.arguments .. ":" .. args.cwd }
			end,
		},
		{
			name = "lua_cmd_string",
			description = "Return a prompt string from a Lua command",
			execute = function(args)
				return "lua-string:" .. args.arguments
			end,
		},
		{
			name = "lua_cmd_error",
			description = "Always fail from a Lua command",
			execute = function(args)
				return { error = "lua command boom" }
			end,
		},
		{
			name = "lua_cmd_note",
			description = "Notify from a Lua command",
			execute = function(args)
				args.ui.notify("lua note " .. args.arguments)
				return nil
			end,
		},
		{
			name = "lua_cmd_ui",
			description = "Use a dialog from a Lua command",
			execute = function(args)
				local choice = args.ui.select("Command", { "one", "two" }, 0)
				if choice == nil then
					return nil
				end
				return { prompt = "selected:" .. choice }
			end,
		},
	},
}

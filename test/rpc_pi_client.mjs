import assert from "node:assert/strict";
import { mkdtemp, readFile, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { pathToFileURL } from "node:url";

const tauPath = process.argv[2];
const clientPath = process.argv[3];

if (!tauPath || !clientPath) {
	console.error("usage: rpc_pi_client.mjs <tau> <rpc-client.ts>");
	process.exit(2);
}

const { RpcClient } = await import(pathToFileURL(clientPath).href);
const tempDir = await mkdtemp(join(tmpdir(), "tau-pi-rpc-"));
const shimPath = join(tempDir, "shim.mjs");
const shim = `
import { spawn } from "node:child_process";

const child = spawn(process.env.TAU_BIN, process.argv.slice(2), { stdio: "inherit" });
child.on("exit", (code, signal) => {
	if (signal) {
		process.exit(signal === "SIGINT" ? 130 : 143);
	}
	process.exit(code ?? 1);
});
for (const signal of ["SIGTERM", "SIGINT", "SIGHUP"]) {
	process.on(signal, () => {
		try {
			child.kill(signal);
		} catch {
			// The child already exited.
		}
	});
}
`;
const client = new RpcClient({
	cliPath: shimPath,
	cwd: tempDir,
	env: { TAU_BIN: tauPath },
	model: "faux/faux",
	args: ["--no-session", "--faux-text", "pi rpc interop"],
});

try {
	await writeFile(shimPath, shim);
	await client.start();

	const state = await client.getState();
	assert.equal(state.model.provider, "faux");
	assert.equal(state.model.id, "faux");
	assert.equal(state.isStreaming, false);

	const models = await client.getAvailableModels();
	assert(models.some((model) => model.provider === "faux" && model.id === "faux"));

	const events = await client.promptAndWait("hello from pi client");
	assert(events.some((event) => event.type === "agent_start"));
	assert(events.some((event) => event.type === "agent_end"));
	assert(events.some((event) => event.type === "agent_settled"));
	assert.equal(await client.getLastAssistantText(), "pi rpc interop");

	const image = await readFile(new URL("./fixtures/images/1x1.png", import.meta.url));
	await client.promptAndWait("image from pi client", [
		{ type: "image", mimeType: "image/png", data: image.toString("base64") },
	]);
	const messages = await client.getMessages();
	assert.equal(messages.length, 4);
	const user = messages[2];
	assert.equal(user.role, "user");
	assert(user.content.some((part) => part.type === "image" && part.mimeType === "image/png"));

	const stats = await client.getSessionStats();
	assert.equal(stats.userMessages, 2);
	assert.equal(stats.assistantMessages, 2);

	const bash = await client.bash("printf interop");
	assert.equal(bash.output, "interop");
	assert.equal(bash.exitCode, 0);
	assert.equal(bash.cancelled, false);
} finally {
	await client.stop();
	await rm(tempDir, { recursive: true, force: true });
}

console.log("rpc_pi_client: ok");

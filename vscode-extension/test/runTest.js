"use strict";
const path = require("path");
const { runTests } = require("@vscode/test-electron");

(async () => {
  const extensionDevelopmentPath = path.resolve(__dirname, "..");
  const extensionTestsPath = path.resolve(__dirname, "suite", "index.js");
  const workspace = path.resolve(__dirname, "..", "test-workspace");
  await runTests({
    extensionDevelopmentPath,
    extensionTestsPath,
    launchArgs: [],
  });
})().catch((e) => {
  console.error("RUN FAILED", e);
  process.exit(1);
});

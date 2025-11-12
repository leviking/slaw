#ifndef CONFIG_H
#define CONFIG_H

enum transport_type {
	TRANSPORT_COMMAND,
};

struct transport {
	enum transport_type type;
	const char *name;
	const char *model;
	const char *system_prompt;
	size_t max_history;
	size_t max_output_tokens;
	double temperature;
	const char *host;
	const char *service;
	const char *path;
	const char *const *cmd;
};

static const char *runtime_env_order[] = {
	"XDG_RUNTIME_DIR",
	"TMPDIR",
	NULL,
};

static const char *default_rundir = "/tmp";
static const char *fifo_root = "slaw";
static const char *default_session = "default";
static const char *default_log_name = "out";
static const char *default_fifo_name = "in";
static const char *default_history_name = "history";
static const char *default_transport_name = "openai";
static const char *api_key_env = "SLAW_API_KEY";
static const char *organization_env = "SLAW_ORG";
static const int default_timeout_ms = 60000; /* per request */
static const size_t max_response_bytes = (512 * 1024);
static const double default_temperature = 0.2;
static const size_t default_max_output_tokens = 512;

static const char *cmd_openai[] = {
	"curl",
	"-sS",
	"-X", "POST",
	"-H", "Content-Type: application/json",
	"--data-binary", "@-",
	"https://api.openai.com/v1/chat/completions",
	NULL
};

static const struct transport transports[] = {
	{
		.type = TRANSPORT_COMMAND,
		.name = "openai",
		.model = "gpt-4o-mini",
		.system_prompt = "You are Slaw, a terse but helpful terminal companion.",
		.max_history = 24,
		.max_output_tokens = 512,
		.temperature = 0.2,
		.cmd = cmd_openai,
	},
};

static const size_t transportslen = sizeof transports / sizeof transports[0];

#endif /* CONFIG_H */

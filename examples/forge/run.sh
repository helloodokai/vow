#!/bin/sh
# Start Forge against Ollama Cloud. Needs OLLAMA_API_KEY; pick another model with VOW_MODEL.
# Vow's model calls speak the OpenAI API, which Ollama Cloud serves at ollama.com/v1.
# Thinking is off: GLM's long reasoning took minutes per attempt, and here the compiler does the checking.
set -e
cd "$(dirname "$0")"
if [ -z "$OLLAMA_API_KEY" ]; then
  echo "Set OLLAMA_API_KEY first (https://ollama.com/settings/keys)." >&2
  exit 1
fi
NO_THINKING='{"reasoning_effort":"none"}'
exec env -u ANTHROPIC_API_KEY \
  OPENAI_API_KEY="$OLLAMA_API_KEY" \
  VOW_MODEL_URL="https://ollama.com/v1/chat/completions" \
  VOW_MODEL="${VOW_MODEL:-glm-5.3}" \
  VOW_MODEL_EXTRA="${VOW_MODEL_EXTRA:-$NO_THINKING}" \
  VOW_MODEL_TIMEOUT="${VOW_MODEL_TIMEOUT:-300}" \
  vowc run main.vow

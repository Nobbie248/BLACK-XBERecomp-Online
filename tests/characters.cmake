execute_process(COMMAND "${PY}" tests/characters.py generated/game - OUTPUT_VARIABLE code COMMAND_ERROR_IS_FATAL ANY)
file(WRITE "${OUT}" "${code}")

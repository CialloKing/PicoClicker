execute_process(
    COMMAND "${PICOPE}" verify xp-extreme "${INPUT}"
    COMMAND_ERROR_IS_FATAL ANY
)
file(RENAME "${INPUT}" "${OUTPUT}")

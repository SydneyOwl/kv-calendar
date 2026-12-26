/* The unit tests link the downloader without starting the UI or writing logs. */
void kv_weather_log_start(const char *endpoint) { (void)endpoint; }
void kv_weather_log_status(int http) { (void)http; }
void kv_weather_log_end(const char *reason) { (void)reason; }

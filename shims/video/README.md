# File playback

`directshow.cpp` implements a native file graph for the engine's FilterGraph,
IMediaControl, IMediaEvent, IMediaSeeking and IBasicAudio calls. It decodes ASF
WMV/WMA using `wmv_decoder.cpp`, delivers bottom-up RGB32/RGB24 IMediaSample
objects through the guest renderer's public IBaseFilter/IPin/IMemInputPin
interfaces, and queues decoded stereo float audio through SDL. Guest callbacks
run on a runtime-created guest thread, preserving its CPU/TLS context.

Playback supports run/pause/stop, absolute/relative start seeking, sample
timestamps, volume, EOF events and graph cleanup. Non-unit rates, nonzero
balance, changing stop positions and unsupported graph operations fail
explicitly. It uses no game renderer offsets, addresses or replacement movies.
The WMVCore writer imports are a separate optional recording facility.

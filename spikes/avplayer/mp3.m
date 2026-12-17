// SPDX-License-Identifier: GPL-3.0-or-later

// A booted guest job, like player.m. Check the decoded tone separately from the
// playback clock: an advancing clock alone cannot distinguish silence (#1641).
#import <AVFoundation/AVFoundation.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static BOOL decode(NSURL* url, unsigned seconds) {
  NSError* error = nil;
  AVAudioFile* file = [[AVAudioFile alloc] initForReading:url error:&error];
  if (!file) {
    fprintf(stderr, "open: %s\n", error.description.UTF8String);
    return NO;
  }
  AVAudioFormat* format = file.processingFormat;
  if (format.sampleRate != 44100 || format.channelCount != 2) return NO;
  AVAudioPCMBuffer* buffer = [[AVAudioPCMBuffer alloc] initWithPCMFormat:format frameCapacity:4096];
  if (!buffer.floatChannelData) return NO;
  unsigned frames = 0, rising[2] = {};
  float last[2] = {};
  AVAudioFramePosition length = file.length;
  if (length <= 0 || length > (seconds + 1) * 44100) return NO;
  while (frames < length) {
    if (![file readIntoBuffer:buffer frameCount:MIN(length - frames, buffer.frameCapacity) error:&error]) {
      fprintf(stderr, "read at %u of %lld: %s\n", frames, length, error.description.UTF8String);
      return NO;
    }
    if (!buffer.frameLength) return NO;
    for (unsigned c = 0; c < 2; ++c) {
      for (unsigned i = 0; i < buffer.frameLength; ++i) {
        float sample = buffer.floatChannelData[c][i];
        if (!isfinite(sample)) return NO;
        // Hysteresis rejects low-level ringing around the encoder delay and padding.
        if (fabsf(sample) < 0.01f) continue;
        if (last[c] < 0 && sample > 0) ++rising[c];
        last[c] = sample;
      }
    }
    frames += buffer.frameLength;
  }
  printf("MP3 frames=%u cycles=%u,%u\n", frames, rising[0], rising[1]);
  double cycles = seconds * 440.0;
  return fabs(frames / 44100.0 - seconds) < 0.1 && fabs(rising[0] - cycles) < 10 && fabs(rising[1] - cycles) < 10;
}

static BOOL play(NSURL* url, unsigned seconds) {
  AVPlayer* player = [AVPlayer playerWithURL:url];
  if (!player) return NO;
  __block BOOL ended = NO;
  NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
  id token = [center addObserverForName:AVPlayerItemDidPlayToEndTimeNotification object:player.currentItem
                                 queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification* note) {
                                   ended = YES;
                                 }];
  [player play];
  double start = NSProcessInfo.processInfo.systemUptime, next = start;
  double limit = start + seconds + 26;
  BOOL advanced = NO, ok = NO;
  while (NSProcessInfo.processInfo.systemUptime < limit) {
    @autoreleasepool {
      [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
      AVPlayerItem* item = player.currentItem;
      if (item.status == AVPlayerItemStatusFailed || player.status == AVPlayerStatusFailed) {
        fprintf(stderr, "play: %s\n", (item.error ?: player.error).description.UTF8String);
        break;
      }
      if (item.status != AVPlayerItemStatusReadyToPlay) continue;
      double pos = CMTimeGetSeconds(player.currentTime), duration = CMTimeGetSeconds(item.duration);
      double now = NSProcessInfo.processInfo.systemUptime;
      if (seconds == 60 && now >= next) {
        printf("MP3 uptime=%.3f pos=%.3f rate=%.3f\n", now, pos, player.rate);
        fflush(stdout);
        next = now + 1;
      }
      if (pos > 0.1 && pos < seconds - 0.5 && player.rate > 0) advanced = YES;
      if (ended && advanced && fabs(duration - seconds) < 0.1 && fabs(pos - duration) < 0.05 && player.rate == 0) {
        printf("AVPlayer stopped at %.3f of %.3f s\n", pos, duration);
        ok = YES;
        break;
      }
    }
  }
  [center removeObserver:token];
  [player pause];
  return ok;
}

int main(int argc, char** argv) {
  @autoreleasepool {
    BOOL progress = argc == 2 && !strcmp(argv[1], "--screen-off");
    if (argc != 1 && !progress) return 2;
    unsigned seconds = progress ? 60 : 4;
    NSURL* url = [NSURL fileURLWithPath:@"/usr/local/tone.mp3"];
    BOOL ok = decode(url, seconds) && play(url, seconds);
    puts(ok ? "ok MP3" : "FAIL MP3");
    return ok ? 0 : 1;
  }
}

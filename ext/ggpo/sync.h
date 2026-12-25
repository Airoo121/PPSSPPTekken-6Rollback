/* -----------------------------------------------------------------------
 * GGPO.net (http://ggpo.net)  -  Copyright 2009 GroundStorm Studios, LLC.
 *
 * Use of this software is governed by the MIT license that can be found
 * in the LICENSE file.
 */

#ifndef _SYNC_H
#define _SYNC_H

#include <algorithm>
#include "types.h"
#include "ggponet.h"
#include "game_input.h"
#include "input_queue.h"
#include "ring_buffer.h"
#include "network/udp_msg.h"

namespace PpssppGGPO {

#define MAX_PREDICTION_FRAMES    8

class SyncTestBackend;

class Sync {
public:
   struct Config {
      GGPOSessionCallbacks    callbacks;
      int                     num_prediction_frames;
      int                     num_players;
      int                     input_size;
      InputPredictor          predictor;
   };
   struct Event {
      enum {
         ConfirmedInput,
      } type;
      union {
         struct {
            GameInput   input;
         } confirmedInput;
      } u;
   };

public:
   Sync(UdpMsg::connect_status *connect_status);
   virtual ~Sync();

   void Init(Config &config);
   // Configure only before any checkpoint or simulation activity. Inputs still advance every frame.
   bool SetCheckpointInterval(int interval);
   // A smaller ring must still cover every possible prediction and aligned prefix.
   bool SetCheckpointCapacity(int capacity);
   bool SetDemandCheckpoints(bool enabled);
   bool SetConfirmedReplayCheckpointPruning(bool enabled);
   // Demand mode only: replays save a root every `interval` frames (2 or 4,
   // at least the live interval). Live prediction keeps its own interval, so
   // a correction root may then lie up to interval - 1 frames before its
   // first missing input; those confirmed frames are simply replayed again.
   bool SetReplayCheckpointInterval(int interval);
   int ReplayCheckpointInterval() const { return std::max(_checkpoint_interval, _replay_checkpoint_interval); }
   unsigned long long GetSkippedReplayCheckpoints() const { return _skipped_replay_checkpoints; }

   void SetLastConfirmedFrame(int frame);
   void SetFrameDelay(int queue, int delay);
   bool NeedsPredictionCheckpoint(int queue) const;
   bool AddLocalInput(int queue, GameInput &input);
   void AddRemoteInput(int queue, GameInput &input);
   int GetConfirmedInputs(void *values, int size, int frame);
   int SynchronizeInputs(void *values, int size);

   void CheckSimulation(int timeout);
   void AdjustSimulation(int seek_to);
   // Emulator-owned frame execution: load/reset now, commit replay frames with
   // IncrementFrame(), then finish at the captured original head.
   bool BeginDeferredRollback(int *end_frame);
   bool HasPendingDeferredRollback();
   // Diagnostics: the first frame simulated with a wrong guess, if any (read only).
   bool FirstWrongFrame(int *frame) { return !CheckSimulationConsistency(frame); }
   void EndDeferredRollback(int end_frame);
   void IncrementFrame(void);

   int GetFrameCount() { return _framecount; }
   bool InRollback() { return _rollingback; }

   bool GetEvent(Event &e);

protected:
   friend SyncTestBackend;

   struct SavedFrame {
      byte    *buf;
      int      cbuf;
      int      frame;
      int      checksum;
      SavedFrame() : buf(NULL), cbuf(0), frame(-1), checksum(0) { }
   };
   struct SavedState {
      SavedFrame frames[MAX_PREDICTION_FRAMES + 2];
      int head;
   };

   void LoadFrame(int frame);
   void SaveCurrentFrame(bool force = false);
   int FindSavedFrameIndex(int frame);
   SavedFrame &GetLastSavedFrame();

   bool CreateQueues(Config &config);
   bool CheckSimulationConsistency(int *seekTo);
   void ResetPrediction(int frameNumber);

protected:
   GGPOSessionCallbacks _callbacks;
   SavedState     _savedstate;
   Config         _config;

   bool           _rollingback;
   int            _last_confirmed_frame;
   int            _framecount;
   int            _max_prediction_frames;
   int            _checkpoint_interval;
   int            _checkpoint_capacity;
   bool           _demand_checkpoints;
   bool           _prune_confirmed_replay_checkpoints;
   int            _replay_checkpoint_interval;
   unsigned long long _skipped_replay_checkpoints;
   int            _replay_checkpoint_root;
   int            _replay_end_frame;

   InputQueue     *_input_queues;

   RingBuffer<Event, 32> _event_queue;
   UdpMsg::connect_status *_local_connect_status;
};

}  // namespace PpssppGGPO

#endif

/* -----------------------------------------------------------------------
 * GGPO.net (http://ggpo.net)  -  Copyright 2009 GroundStorm Studios, LLC.
 *
 * Use of this software is governed by the MIT license that can be found
 * in the LICENSE file.
 */

#include "sync.h"
#include <algorithm>

namespace PpssppGGPO {

Sync::Sync(UdpMsg::connect_status *connect_status) :
 _local_connect_status(connect_status),
 _input_queues(NULL)
{
   _framecount = 0;
   _last_confirmed_frame = -1;
   _max_prediction_frames = 0;
   _checkpoint_interval = 1;
   _checkpoint_capacity = ARRAY_SIZE(_savedstate.frames);
   _demand_checkpoints = false;
   _prune_confirmed_replay_checkpoints = false;
   _replay_checkpoint_interval = 0;
   _skipped_replay_checkpoints = 0;
   _replay_checkpoint_root = -1;
   _replay_end_frame = -1;
   memset(&_savedstate, 0, sizeof(_savedstate));
   _callbacks = {};
   _rollingback = false;
}

Sync::~Sync()
{
   /*
    * Delete frames manually here rather than in a destructor of the SavedFrame
    * structure so we can efficently copy frames via weak references.
    */
   for (int i = 0; i < ARRAY_SIZE(_savedstate.frames); i++) {
      if (_callbacks.free_buffer && _savedstate.frames[i].buf) _callbacks.free_buffer(_savedstate.frames[i].buf);
   }
   delete [] _input_queues;
   _input_queues = NULL;
}

void
Sync::Init(Sync::Config &config)
{
   _config = config;
   _callbacks = config.callbacks;
   _framecount = 0;
   _rollingback = false;

   _max_prediction_frames = config.num_prediction_frames;

   CreateQueues(config);
}

bool
Sync::SetCheckpointInterval(int interval)
{
   if ((interval != 1 && interval != 2 && interval != 4) || _framecount != 0 || _rollingback) {
      return false;
   }
   const int prediction = std::max(0, _max_prediction_frames - 1);
   if (_checkpoint_capacity < 1 + (prediction + interval - 1) / interval) {
      return false;
   }
   for (const auto &state : _savedstate.frames) {
      if (state.buf) {
         return false;
      }
   }
   _checkpoint_interval = interval;
   return true;
}

bool
Sync::SetCheckpointCapacity(int capacity)
{
   const int prediction = std::max(0, _max_prediction_frames - 1);
   const int required = 1 + (prediction + _checkpoint_interval - 1) / _checkpoint_interval;
   if (capacity < required || capacity > ARRAY_SIZE(_savedstate.frames) || _framecount != 0 || _rollingback) {
      return false;
   }
   for (const auto &state : _savedstate.frames) {
      if (state.buf) {
         return false;
      }
   }
   _checkpoint_capacity = capacity;
   return true;
}

void
Sync::SetLastConfirmedFrame(int frame)
{
   _last_confirmed_frame = frame;
   if (_last_confirmed_frame > 0) {
      // A correction starts at the checkpoint preceding the first missing
      // input. Keep its confirmed prefix too, even after confirmations advance.
      // Preserve the original one-frame retention when no longer prefix exists.
      const int prefix = (frame % _checkpoint_interval + 1) % _checkpoint_interval;
      int discard_frame = frame - std::max(1, prefix);
      if (_demand_checkpoints && frame < _framecount - 1) {
         // Demand roots need not lie on the global stride grid. A partial
         // confirmation must retain the actual root of the next missing input,
         // including any earlier confirmed inputs that root must replay.
         const long long missing = (long long)frame + 1;
         int checkpoint = -1;
         for (int i = 0; i < _checkpoint_capacity; ++i) {
            const auto &state = _savedstate.frames[i];
            if (state.frame <= missing && state.frame > checkpoint) checkpoint = state.frame;
         }
         ASSERT(checkpoint >= 0 && missing - checkpoint < ReplayCheckpointInterval());
         discard_frame = std::min(discard_frame, checkpoint - 1);
      }
      for (int i = 0; i < _config.num_players; i++) {
         if (discard_frame >= 0) {
            _input_queues[i].DiscardConfirmedFrames(discard_frame);
         }
      }
   }
   if (_demand_checkpoints && !_rollingback && frame >= _framecount - 1) {
      // No completed update is speculative. A subsequent prediction takes a
      // fresh checkpoint before it executes, so these old roots are unnecessary.
      for (auto &state : _savedstate.frames) {
         if (state.buf) _callbacks.free_buffer(state.buf);
         state = SavedFrame{};
      }
      _savedstate.head = 0;
   }
}

bool
Sync::SetDemandCheckpoints(bool enabled)
{
   if (_framecount != 0 || _rollingback || (!enabled && _prune_confirmed_replay_checkpoints)) return false;
   for (const auto &state : _savedstate.frames) {
      if (state.buf) return false;
   }
   _demand_checkpoints = enabled;
   return true;
}

bool
Sync::SetReplayCheckpointInterval(int interval)
{
   if ((interval != 2 && interval != 4) || interval < _checkpoint_interval || !_demand_checkpoints ||
       _framecount != 0 || _rollingback) return false;
   for (const auto &state : _savedstate.frames) {
      if (state.buf) return false;
   }
   // The newest root a correction can need still has at most one retained
   // save per two frames after it, so the live ring size stays sufficient.
   _replay_checkpoint_interval = interval;
   return true;
}

bool
Sync::SetConfirmedReplayCheckpointPruning(bool enabled)
{
   if (_framecount != 0 || _rollingback || (enabled && !_demand_checkpoints)) return false;
   for (const auto &state : _savedstate.frames) {
      if (state.buf) return false;
   }
   _prune_confirmed_replay_checkpoints = enabled;
   return true;
}

bool
Sync::NeedsPredictionCheckpoint(int queue) const
{
   if (!_demand_checkpoints || _rollingback || queue < 0 || queue >= _config.num_players) return false;
   bool predicting = false;
   for (int i = 0; i < _config.num_players; ++i)
      if (i != queue && _input_queues[i].GetLastConfirmedFrame() < _framecount) predicting = true;
   const auto &last = _savedstate.frames[(_savedstate.head + _checkpoint_capacity - 1) % _checkpoint_capacity];
   return predicting && (!last.buf || _framecount - last.frame >= _checkpoint_interval);
}

bool
Sync::AddLocalInput(int queue, GameInput &input)
{
   int frames_behind = _framecount - _last_confirmed_frame;
   if (_framecount >= _max_prediction_frames && frames_behind >= _max_prediction_frames) {
      Log("Rejecting input from emulator: reached prediction barrier.\n");
      return false;
   }

   if (_demand_checkpoints) {
      if (NeedsPredictionCheckpoint(queue)) SaveCurrentFrame(true);
   } else if (_framecount == 0) {
      SaveCurrentFrame();
   }

   Log("Sending undelayed local frame %d to queue %d.\n", _framecount, queue);
   input.frame = _framecount;
   _input_queues[queue].AddInput(input);

   return true;
}

void
Sync::AddRemoteInput(int queue, GameInput &input)
{
   _input_queues[queue].AddInput(input);
}

int
Sync::GetConfirmedInputs(void *values, int size, int frame)
{
   int disconnect_flags = 0;
   char *output = (char *)values;

   ASSERT(size >= _config.num_players * _config.input_size);

   memset(output, 0, size);
   for (int i = 0; i < _config.num_players; i++) {
      GameInput input;
      if (_local_connect_status[i].disconnected && frame > _local_connect_status[i].last_frame) {
         disconnect_flags |= (1 << i);
         input.erase();
      } else {
         _input_queues[i].GetConfirmedInput(frame, &input);
      }
      memcpy(output + (i * _config.input_size), input.bits, _config.input_size);
   }
   return disconnect_flags;
}

int
Sync::SynchronizeInputs(void *values, int size)
{
   int disconnect_flags = 0;
   char *output = (char *)values;

   ASSERT(size >= _config.num_players * _config.input_size);

   memset(output, 0, size);
   for (int i = 0; i < _config.num_players; i++) {
      GameInput input;
      if (_local_connect_status[i].disconnected && _framecount > _local_connect_status[i].last_frame) {
         disconnect_flags |= (1 << i);
         input.erase();
      } else {
         _input_queues[i].GetInput(_framecount, &input);
      }
      memcpy(output + (i * _config.input_size), input.bits, _config.input_size);
   }
   return disconnect_flags;
}

void
Sync::CheckSimulation(int timeout)
{
   int seek_to;
   if (!CheckSimulationConsistency(&seek_to)) {
      AdjustSimulation(seek_to);
   }
}

void
Sync::IncrementFrame(void)
{
   _framecount++;
   if (!_demand_checkpoints) SaveCurrentFrame();
   else if (_rollingback && _framecount < _replay_end_frame && (_framecount - _replay_checkpoint_root) % ReplayCheckpointInterval() == 0) {
      // An intermediate root is unnecessary when its whole interval through
      // the retained head already has real inputs. Keep the preceding root
      // whenever an unresolved input falls inside the next interval. Never
      // prune live prediction captures or rely on the predicted input value.
      bool confirmed = _prune_confirmed_replay_checkpoints && _replay_end_frame >= _framecount;
      const int end = (int)std::min((long long)_replay_end_frame, (long long)_framecount + ReplayCheckpointInterval());
      for (int i = 0; confirmed && i < _config.num_players; ++i)
         confirmed = _input_queues[i].GetLastConfirmedFrame() >= end - 1;
      if (confirmed) ++_skipped_replay_checkpoints;
      else SaveCurrentFrame(true);
   }
}

void
Sync::AdjustSimulation(int seek_to)
{
   int framecount = _framecount;
   _replay_end_frame = framecount;

   Log("Catching up\n");
   _rollingback = true;

   /*
    * Flush our input queue and load the last frame.
    */
   LoadFrame(seek_to);
   ASSERT(_framecount <= seek_to && seek_to - _framecount < ReplayCheckpointInterval());
   const int count = framecount - _framecount;

   /*
    * Advance frame by frame (stuffing notifications back to
    * the master).
    */
   ResetPrediction(_framecount);
   for (int i = 0; i < count; i++) {
      ASSERT(_callbacks.advance_frame(0));
   }
   ASSERT(_framecount == framecount);

   _rollingback = false;
   _replay_end_frame = -1;

   Log("---\n");
}

bool
Sync::HasPendingDeferredRollback()
{
   int seek_to;
   return !_rollingback && !CheckSimulationConsistency(&seek_to) && seek_to >= 0 && seek_to < _framecount;
}

bool
Sync::BeginDeferredRollback(int *end_frame)
{
   ASSERT(end_frame && !_rollingback);
   int seek_to;
   if (CheckSimulationConsistency(&seek_to)) {
      return false;
   }
   ASSERT(seek_to >= 0 && seek_to < _framecount);
   *end_frame = _framecount;
   _replay_end_frame = _framecount;
   _rollingback = true;
   LoadFrame(seek_to);
   ResetPrediction(_framecount);
   return true;
}

void
Sync::EndDeferredRollback(int end_frame)
{
   ASSERT(_rollingback && _framecount == end_frame);
   _rollingback = false;
   _replay_end_frame = -1;
}

void
Sync::LoadFrame(int frame)
{
   ASSERT(frame >= 0 && frame <= _framecount);
   // A missing prediction can lie between checkpoints. Require its exact
   // preceding checkpoint; an older gap or a future state cannot repair it.
   int checkpoint = frame - frame % _checkpoint_interval;
   if (_demand_checkpoints) {
      checkpoint = -1;
      for (int i = 0; i < _checkpoint_capacity; ++i) {
         const auto &candidate = _savedstate.frames[i];
         if (candidate.frame <= frame && candidate.frame > checkpoint) checkpoint = candidate.frame;
      }
      ASSERT(checkpoint >= 0 && frame - checkpoint < ReplayCheckpointInterval());
   }
   if (checkpoint == _framecount) {
      Log("Skipping NOP.\n");
      return;
   }

   // Move the head pointer back and load it up
   _savedstate.head = FindSavedFrameIndex(checkpoint);
   SavedFrame *state = _savedstate.frames + _savedstate.head;

   Log("=== Loading frame info %d (size: %d  checksum: %08x).\n",
       state->frame, state->cbuf, state->checksum);

   ASSERT(state->buf && state->cbuf);
   ASSERT(_callbacks.load_game_state(state->buf, state->cbuf));

   // Reset framecount and the head of the state ring-buffer to point in
   // advance of the current frame (as if we had just finished executing it).
   _framecount = state->frame;
   _replay_checkpoint_root = state->frame;
   _savedstate.head = (_savedstate.head + 1) % _checkpoint_capacity;
   if (_prune_confirmed_replay_checkpoints || ReplayCheckpointInterval() > _checkpoint_interval) {
      // A pruned or wider-spaced replay save no longer overwrites every
      // following old ring slot. Remove obsolete speculative images now so a later lookup cannot select a
      // stale duplicate instead of its newly corrected replacement.
      for (auto &candidate : _savedstate.frames) {
         if (candidate.buf && candidate.frame > checkpoint) {
            _callbacks.free_buffer(candidate.buf);
            candidate = SavedFrame{};
         }
      }
   }
}

void
Sync::SaveCurrentFrame(bool force)
{
   if (!force && _framecount % _checkpoint_interval != 0) {
      return;
   }
   /*
    * See StateCompress for the real save feature implemented by FinalBurn.
    * Write everything into the head, then advance the head pointer.
    */
   SavedFrame *state = _savedstate.frames + _savedstate.head;
   if (state->buf) {
      _callbacks.free_buffer(state->buf);
      state->buf = NULL;
   }
   state->frame = _framecount;
   ASSERT(_callbacks.save_game_state(&state->buf, &state->cbuf, &state->checksum, state->frame));
   ASSERT(state->buf && state->cbuf > 0);

   Log("=== Saved frame info %d (size: %d  checksum: %08x).\n", state->frame, state->cbuf, state->checksum);
   _savedstate.head = (_savedstate.head + 1) % _checkpoint_capacity;
}

Sync::SavedFrame&
Sync::GetLastSavedFrame()
{
   int i = _savedstate.head - 1;
   if (i < 0) {
      i = _checkpoint_capacity - 1;
   }
   return _savedstate.frames[i];
}


int
Sync::FindSavedFrameIndex(int frame)
{
   int i, count = _checkpoint_capacity;
   for (i = 0; i < count; i++) {
      if (_savedstate.frames[i].frame == frame && _savedstate.frames[i].buf && _savedstate.frames[i].cbuf > 0) {
         break;
      }
   }
   if (i == count) {
      ASSERT(false);
   }
   return i;
}


bool
Sync::CreateQueues(Config &config)
{
   delete [] _input_queues;
   _input_queues = new InputQueue[_config.num_players];

   for (int i = 0; i < _config.num_players; i++) {
      _input_queues[i].Init(i, _config.input_size);
      _input_queues[i].SetPredictor(_config.predictor);
   }
   return true;
}

bool
Sync::CheckSimulationConsistency(int *seekTo)
{
   int first_incorrect = GameInput::NullFrame;
   for (int i = 0; i < _config.num_players; i++) {
      int incorrect = _input_queues[i].GetFirstIncorrectFrame();
      Log("considering incorrect frame %d reported by queue %d.\n", incorrect, i);

      if (incorrect != GameInput::NullFrame && (first_incorrect == GameInput::NullFrame || incorrect < first_incorrect)) {
         first_incorrect = incorrect;
      }
   }

   if (first_incorrect == GameInput::NullFrame) {
      Log("prediction ok.  proceeding.\n");
      return true;
   }
   *seekTo = first_incorrect;
   return false;
}

void
Sync::SetFrameDelay(int queue, int delay)
{
   _input_queues[queue].SetFrameDelay(delay);
}


void
Sync::ResetPrediction(int frameNumber)
{
   for (int i = 0; i < _config.num_players; i++) {
      _input_queues[i].ResetPrediction(frameNumber);
   }
}


bool
Sync::GetEvent(Event &e)
{
   if (_event_queue.size()) {
      e = _event_queue.front();
      _event_queue.pop();
      return true;
   }
   return false;
}



}  // namespace PpssppGGPO

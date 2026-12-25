/* -----------------------------------------------------------------------
 * GGPO.net (http://ggpo.net)  -  Copyright 2009 GroundStorm Studios, LLC.
 *
 * Use of this software is governed by the MIT license that can be found
 * in the LICENSE file.
 */

#ifndef _INPUT_QUEUE_H
#define _INPUT_QUEUE_H

#include "game_input.h"

namespace PpssppGGPO {

#define INPUT_QUEUE_LENGTH    128
#define DEFAULT_INPUT_SIZE      4

/*
 * Optional game-specific prediction. observe() sees every added input in order
 * and keeps what it needs in state (zeroed at the start); predict() turns bits
 * from one frame's input into the next frame's prediction and advances state.
 * Both must depend on their arguments only. Without them the last input repeats.
 */
struct InputPredictor {
   enum { STATE_SIZE = 64 };
   void (*observe)(unsigned char *state, const char *bits, int size);
   void (*predict)(unsigned char *state, char *bits, int size);
};

class InputQueue {
public:
   InputQueue(int input_size = DEFAULT_INPUT_SIZE);
   ~InputQueue();

public:
   void Init(int id, int input_size);
   int GetLastConfirmedFrame();
   int GetFirstIncorrectFrame();
   int GetLength() { return _length; }

   void SetPredictor(const InputPredictor &predictor) { _predictor = predictor; }
   void SetFrameDelay(int delay) { _frame_delay = delay; }
   void ResetPrediction(int frame);
   void DiscardConfirmedFrames(int frame);
   bool GetConfirmedInput(int frame, GameInput *input);
   bool GetInput(int frame, GameInput *input);
   void AddInput(GameInput &input);

protected:
   int AdvanceQueueHead(int frame);
   void AddDelayedInputToQueue(GameInput &input, int i);
   void Log(const char *fmt, ...);

protected:
   void PredictNext(GameInput &input, unsigned char *state);

   InputPredictor       _predictor;
   unsigned char        _observed_state[InputPredictor::STATE_SIZE];   // after _last_added_frame
   unsigned char        _predicted_state[InputPredictor::STATE_SIZE];  // after _prediction
   int                  _id;
   int                  _head;
   int                  _tail;
   int                  _length;
   bool                 _first_frame;

   int                  _last_user_added_frame;
   int                  _last_added_frame;
   int                  _first_incorrect_frame;
   int                  _last_frame_requested;

   int                  _frame_delay;

   GameInput            _inputs[INPUT_QUEUE_LENGTH];
   GameInput            _prediction;
};

}  // namespace PpssppGGPO

#endif

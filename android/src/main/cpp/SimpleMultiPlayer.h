/*
 * Copyright 2019 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef _PLAYER_SIMPLEMULTIPLAYER_H_
#define _PLAYER_SIMPLEMULTIPLAYER_H_

#include <atomic>
#include <vector>

#include <oboe/Oboe.h>

#include "MasterLimiter.h"
#include "SampleSource.h"

namespace iolib {

/**
 * A simple streaming player for multiple SampleBuffers.
 */
    class SimpleMultiPlayer  {
    public:
        SimpleMultiPlayer();

        void setupAudioStream(int32_t channelCount);
        void teardownAudioStream();

        bool openStream();
        bool startStream();

        int getSampleRate() { return mSampleRate; }

        void addSampleSource(SampleSource* source);

        /**
         * Deallocates and deletes all added source/buffer (see addSampleSource()).
         */
        void unloadSampleData();

        void pause();
        void resume();

        void stopAllSources();
        void startAllSources();
        void setPauseMode() { isPlaying = false; }

        bool getOutputReset() { return mOutputReset; }
        void clearOutputReset() { mOutputReset = false; }

        void setPan(int index, float pan);
        float getPan(int index);

        void setGain(int index, float gain);
        float getGain(int index);
        // Seeks to a fraction of the song. Safe while the stream is playing.
        void setPosition(float position);
        // The pending seek if there is one, otherwise the first track's position.
        float getPosition();

    private:
        class MyDataCallback : public oboe::AudioStreamDataCallback {
        public:
            MyDataCallback(SimpleMultiPlayer *parent) : mParent(parent) {}

            oboe::DataCallbackResult onAudioReady(
                    oboe::AudioStream *audioStream,
                    void *audioData,
                    int32_t numFrames) override;

        private:
            SimpleMultiPlayer *mParent;
        };

        class MyErrorCallback : public oboe::AudioStreamErrorCallback {
        public:
            MyErrorCallback(SimpleMultiPlayer *parent) : mParent(parent) {}

            virtual ~MyErrorCallback() {
            }

            void onErrorAfterClose(oboe::AudioStream *oboeStream, oboe::Result error) override;

        private:
            SimpleMultiPlayer *mParent;
        };

        // Oboe Audio Stream
        std::shared_ptr<oboe::AudioStream> mAudioStream;

        // Playback Audio attributes
        int32_t mChannelCount;
        int32_t mSampleRate;

        // Sample Data
        int32_t mNumSampleSources;
        std::vector<SampleSource*>  mSampleSources;

        bool    mOutputReset;

        // +6 dB and a -1 dBFS limiter on the summed mix.
        audiomixer::MasterLimiter mLimiter;

        // Written by setPosition, applied by the audio callback.
        static constexpr float kNoSeek = -1.0f;
        std::atomic<float> mPendingSeek{kNoSeek};
        static_assert(std::atomic<float>::is_always_lock_free, "the audio callback must not lock");
        void applyPosition(float position);

        std::shared_ptr<MyDataCallback> mDataCallback;
        std::shared_ptr<MyErrorCallback> mErrorCallback;

        float position;
        bool isPlaying;
    };

}
#endif //_PLAYER_SIMPLEMULTIPLAYER_H_
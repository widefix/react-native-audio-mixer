/*
 * Copyright (C) 2020 The Android Open Source Project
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

#ifndef _PLAYER_SAMPLESOURCE_
#define _PLAYER_SAMPLESOURCE_

#include <algorithm>
#include <cstdint>

#include "stream/FileInputStream.h"
#include "wav/WavStreamReader.h"
#include "fstream"
#include <fcntl.h>
#include <unistd.h>
#include <android/log.h>

namespace iolib {
    class SampleSource {
    public:
        // Pan position of the audio in a stereo mix
        // [left:-1.0f] <- [center: 0.0f] -> -[right: 1.0f]
        static constexpr float PAN_HARDLEFT = -1.0f;
        static constexpr float PAN_HARDRIGHT = 1.0f;
        static constexpr float PAN_CENTER = 0.0f;

        SampleSource(const char* fileName, float pan);
        virtual ~SampleSource() {
            close(mFileDescriptor);
        }

        void setPlayMode() { mCurSampleIndex = 0; mIsPlaying = true; }
        void setStopMode() { mIsPlaying = false; mCurSampleIndex = 0; }
        float getDuration() { return mReader.getNumSampleFrames() / (float)mReader.getSampleRate(); }

        bool isPlaying() { return mIsPlaying; }

        void setPan(float pan) {
            if (pan < PAN_HARDLEFT) {
                mPan = PAN_HARDLEFT;
            } else if (pan > PAN_HARDRIGHT) {
                mPan = PAN_HARDRIGHT;
            } else {
                mPan = pan;
            }
            calcGainFactors();
        }

        float getPan() {
            return mPan;
        }

        void setGain(float gain) {
            mGain = gain;
            calcGainFactors();
        }

        float getGain() {
            return mGain;
        }

        virtual void mixAudio(float* outBuff, int numChannels, int32_t numFrames);
        float getPosition();
        void setPosition(float position);
        float getAmplitude();

    protected:
        int32_t mCurSampleIndex;

        bool mIsPlaying;

        // Logical pan value
        float mPan;

        // precomputed channel gains for pan
        float mLeftGain;
        float mRightGain;

        // Overall gain
        float mGain;

    private:
        int mFileDescriptor;
        const char* mFileName;
        float mMinDecibels;
        float mMaxDecibels;
        float mLastAmplitude = 0.0f;

        static constexpr int32_t kMaxSampleChannels = 2;
        static constexpr int32_t kMixChunkFrames = 1024;
        float mMixBuffer[kMixChunkFrames * kMaxSampleChannels];

        parselib::FileInputStream mStream;
        parselib::WavStreamReader mReader;

        void calcGainFactors() {
            // Same balance law as iOS and the web: center leaves both channels at full gain,
            // and panning only turns the opposite channel down.
            mLeftGain = mGain * std::min(1.0f, 1.0f - mPan);
            mRightGain = mGain * std::min(1.0f, 1.0f + mPan);
        }


    };

} // namespace wavlib

#endif //_PLAYER_SAMPLESOURCE_
/*
  Wavedeck MilkDrop 3 engine - FFT.
  Ported unchanged (apart from formatting and the namespace) from vis_milk2/fft.h|cpp of the
  MilkDrop 3 sources. Copyright 2005-2013 Nullsoft, Inc. BSD 3-clause licence (see LICENSE).
*/
#pragma once
namespace md3 {
class FFT
{
public:
    FFT();
    ~FFT();
    void Init(int samples_in, int samples_out, int bEqualize = 1, float envelope_power = 1.0f);
    void time_to_frequency_domain(float *in_wavedata, float *out_spectraldata);
    int  GetNumFreq() { return NFREQ; }
    void CleanUp();
private:
    int m_samples_in = 0;
    int NFREQ = 0;
    void InitEnvelopeTable(float power);
    void InitEqualizeTable();
    void InitBitRevTable();
    void InitCosSinTable();
    int   *bitrevtable = nullptr;
    float *envelope = nullptr;
    float *equalize = nullptr;
    float *temp1 = nullptr;
    float *temp2 = nullptr;
    float (*cossintable)[2] = nullptr;
};
}

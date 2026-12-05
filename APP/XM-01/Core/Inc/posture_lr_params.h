/* Auto-generated from cleaned data after excluding data_0720:131.
 * Model: 7-D normalized central moments + StandardScaler + LR(C=1, balanced).
 * Labels: 0=仰卧, 1=左侧卧, 2=右侧卧.
 */
#ifndef POSTURE_LR_PARAMS_H
#define POSTURE_LR_PARAMS_H
#define LR_N_FEATURES 7
#define LR_N_CLASSES 3
static const float g_lr_update_scaler_mean[7] = {
    4.611677247e-03f, 2.143001330e-05f, -3.878601537e-05f, -5.397056995e-07f, 1.017657018e-03f, 6.232630027e-06f, 6.367357403e-07f
};

static const float g_lr_update_scaler_scale[7] = {
    1.151315941e-03f, 9.024656985e-05f, 7.580729852e-04f, 3.788685919e-05f, 2.859877619e-04f, 2.096267661e-05f, 1.295271196e-05f
};

static const float g_lr_update_coef[3][7] = {
    {-4.085806138e-03f, 1.614185910e+00f, 5.358917688e-01f, -1.375613961e+00f, 2.579212803e+00f, 8.569446202e-02f, -1.796725287e+00f},
    {4.728163359e-01f, -3.274326203e-01f, 5.472470410e+00f, 4.815935351e+00f, -2.013950095e+00f, -1.538061421e+00f, 5.826746533e+00f},
    {-4.687305298e-01f, -1.286753290e+00f, -6.008362179e+00f, -3.440321390e+00f, -5.652627077e-01f, 1.452366958e+00f, -4.030021246e+00f}
};

static const float g_lr_update_intercept[3] = {
    3.786547644e+00f, -3.065920796e+00f, -7.206268472e-01f
};

#endif /* POSTURE_LR_PARAMS_H */

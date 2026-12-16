/*
 * QMI, for ath10k: only the names its header declares things with. The driver's QMI file is not
 * built (lx_snoc.c says what is in its place).
 */
#ifndef _LX10K_LINUX_SOC_QCOM_QMI_H
#define _LX10K_LINUX_SOC_QCOM_QMI_H

#include <linux/types.h>
#include <linux/qrtr.h>

struct qmi_handle { int unused; };
struct qmi_elem_info { int unused; };
struct qmi_response_type_v01 { u16 result, error; };

#endif

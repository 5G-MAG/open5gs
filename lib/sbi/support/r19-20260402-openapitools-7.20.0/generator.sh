#!/bin/sh

###  Ubuntu 20.04(focal) is not working
#export C_POST_PROCESS_FILE="/usr/bin/uncrustify --no-backup"
#export UNCRUSTIFY_CONFIG="./openapi-generator/uncrustify-rules.cfg"

openapi_generator_cli="openapi-generator-cli"

$openapi_generator_cli generate -i ./modified/TS29518_Namf_MT.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29518_Namf_MBSCommunication.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29532_Nmbsmf_MBSSession.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29532_Nmbsmf_TMGI.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29537_Npcf_MBSPolicyControl.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29537_Npcf_MBSPolicyAuthorization.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29518_Namf_MBSBroadcast.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29573_N32_Handshake.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29504_Nudr_DR.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
# The paths of TS 29.519 clause 5.2.16 are not in TS29504_Nudr_DR.yaml, so only the two data types of the MBS Session Policy Control Data are generated
$openapi_generator_cli generate -i ./modified/TS29519_Policy_Data.yaml -c ./openapi-generator/config.yaml -g c --global-property models=MbsSessPolCtrlData:MbsSessPolDataId -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29521_Nbsf_Management.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29531_Nnssf_NSSelection.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29507_Npcf_AMPolicyControl.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29512_Npcf_SMPolicyControl.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29514_Npcf_PolicyAuthorization.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29503_Nudm_SDM.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29503_Nudm_UECM.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29503_Nudm_UEAU.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29509_Nausf_UEAuthentication.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29502_Nsmf_PDUSession.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29518_Namf_Communication.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
# TS29518_Namf_EventExposure.yaml is reduced in patched/ and modified/: the signalling measurement types are left out, since their FailureReason and NfSignallingInfo names are taken by the types of other services. Of what it writes, transport_protocol and modify_subscription_request are not tracked (the tree keeps the TransportProtocol of TS 29.510; the PATCH body is read as a list of patch items)
$openapi_generator_cli generate -i ./modified/TS29518_Namf_EventExposure.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29510_Nnrf_NFDiscovery.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS29510_Nnrf_NFManagement.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1
$openapi_generator_cli generate -i ./modified/TS32291_Nchf_ConvergedCharging.yaml -c ./openapi-generator/config.yaml -g c -o ../../openapi || exit 1

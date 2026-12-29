import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {createRequire} from 'node:module';
import {resolve} from 'node:path';
import test from 'node:test';
import {pathToFileURL} from 'node:url';

const converterUrl = process.env.SEN6X_CONVERTER_PATH
                         ? pathToFileURL(process.env.SEN6X_CONVERTER_PATH)
                         : new URL('../zigbee2mqtt/sen6x.mjs', import.meta.url);
const require = createRequire(converterUrl);
const {getOtaFirmware, getOtaIndex, parseOtaImage} =
    require('zigbee-herdsman/dist/controller/helpers/ota');
const {default : Device} =
    require('zigbee-herdsman/dist/controller/model/device');
const imagePath = resolve(process.env.OTA_IMAGE_FIXTURE);
const indexPath = resolve(process.env.OTA_INDEX_FIXTURE);
const raw = readFileSync(imagePath);
const [metadata] = JSON.parse(readFileSync(indexPath, 'utf8'));

test('Zigbee2MQTT parses the generated firmware container and ESP application',
     () => {
       const image = parseOtaImage(raw);
       const build = image.header.otaHeaderString.replace(/\0+$/, '')
                         .slice('SEN6x '.length);
       assert.match(build, /^v?\d+\.\d+\.\d+-[0-9a-f]{8}$/);
       assert.equal(metadata.fileName, `sen6x-zigbee-esp32c6-${build}.ota`);
       assert.ok(metadata.url.endsWith(metadata.fileName));
       assert.equal(image.header.manufacturerCode, 0xfff1);
       assert.equal(image.header.imageType, 0x0661);
       assert.equal(image.header.fileVersion, metadata.fileVersion);
       assert.equal(image.header.minimumHardwareVersion, 1);
       assert.equal(image.header.maximumHardwareVersion, 1);
       assert.equal(image.header.totalImageSize, raw.length);
       assert.equal(image.header.totalImageSize, metadata.fileSize);
       assert.equal(image.elements.length, 1);

       const [application] = image.elements;
       assert.equal(application.tagId, 0);
       assert.equal(application.data[0], 0xe9);
       assert.equal(application.data.readUInt16LE(12), 13);
       assert.equal(application.data.readUInt32LE(32), 0xabcd5432);
       assert.equal(
           application.data.subarray(80, 112).toString().split('\0')[0],
           'sen6x_zigbee');
       assert.ok(application.data.includes(Buffer.from(build)));

       const version = application.data.subarray(48, 80)
                           .toString()
                           .split('\0')[0]
                           .split('.')
                           .map(Number);
       assert.equal(
           (version[0] * 2 ** 24 + version[1] * 2 ** 16 + version[2] * 2 ** 8),
           metadata.fileVersion);
     });

test('Zigbee2MQTT loads the custom index and validates the firmware checksum',
     async () => {
       const index = await getOtaIndex({url : indexPath});
       assert.deepEqual(index, [ metadata ]);
       assert.equal(index[0].modelId, 'SEN6x-Router');
       assert.deepEqual(index[0].manufacturerName, [ 'DIY-SEN6' ]);
       assert.deepEqual(await getOtaFirmware(imagePath, metadata.sha512), raw);
       await assert.rejects(getOtaFirmware(imagePath, '0'.repeat(128)),
                            /checksum/);
     });

test(
    'Zigbee2MQTT matches this device and offers only newer firmware for its hardware',
    async () => {
      const source = {url : indexPath};
      const current = {
        manufacturerCode : 0xfff1,
        imageType : 0x0661,
        fileVersion : metadata.fileVersion - 0x100,
        hardwareVersion : 1,
      };
      const device = {
        ieeeAddr : '0x00124b0000000001',
        modelID : 'SEN6x-Router',
        manufacturerName : 'DIY-SEN6',
        meta : {},
        findMatchingOtaImage : Device.prototype.findMatchingOtaImage,
      };
      const extra = {manufacturerName : 'DIY-SEN6', modelId : 'SEN6x-Router'};
      const endpoint = {ID : 1};
      const check = (request) => Device.prototype.checkOta.call(
          device, source, request, extra, endpoint);
      assert.equal((await check(current)).available, true);
      assert.equal(
          (await check({...current, fileVersion : metadata.fileVersion}))
              .available,
          false);
      assert.equal((await check({
                     ...current,
                     fileVersion : metadata.fileVersion + 0x100
                   })).available,
                   false);
      assert.equal((await check({...current, hardwareVersion : 2})).available,
                   false);
      assert.equal((await check({...current, imageType : 0x0662})).available,
                   false);
      assert.equal(
          (await check({...current, manufacturerCode : 0x131b})).available,
          false);
    });
